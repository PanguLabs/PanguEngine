"""从最终 APK / App 读取逻辑成员，并与本轮 Stage 回执比对。"""
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import zipfile


HOST_TOOLS = re.compile(
    r"Pangu(BuildTool|AssetTools|DerivedDataCache|BuiltinCook|RenderAssetTool|AssetInspection|InputCookCore|SceneCookCore)"
    r"|Pangu(SceneEditor|Editor|MetaTool|ProjectBuildLauncher)|ForgeAssetPipeline|AssetPipelineCmd",
    re.IGNORECASE)


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def unique(paths):
    seen = set()
    for path in paths:
        require("\\" not in path and not {"", ".", ".."}.intersection(path.split("/")), "unsafe member")
        key = path.casefold()
        require(key not in seen, "duplicate member")
        seen.add(key)


def rejected(reason, operation):
    try:
        operation()
    except ValueError as error:
        if str(error) == reason:
            return
        raise
    raise ValueError(f"accepted negative control {reason}")


def checked_bytes(data, record):
    require(len(data) == record["size"] and digest(data) == record["sha256"], "member bytes")
    return data


def read_manifest(receipt, batch, target, project, layout="bundle"):
    require(receipt["batch"] == batch, "stale receipt")
    require(receipt["targetId"] == target and receipt["projectId"] == project, "receipt identity")
    raw = Path(receipt["manifestPath"]).read_bytes()
    require(digest(raw) == receipt["manifestHash"], "manifest digest")
    manifest = json.loads(raw)
    require(manifest["batch"] == batch and manifest["layout"] == layout and
            manifest["target"] == target and manifest["projectId"] == project, "manifest identity")
    unique(row["path"] for row in manifest["members"])
    return manifest


def check_catalog(files, target, project):
    entry = json.loads(files["Current.json"])
    require(entry["target"] == target, "wrong target")
    require(entry["projectId"] == project and entry["version"] == 1 and
            entry["root"] == "CompiledAssets", "entry identity")
    binding, = entry["catalogs"]
    require(binding["path"] == "Catalog.json" and binding["owner"] == "Project", "catalog path")
    root = entry["root"] + "/"
    catalog = json.loads(checked_bytes(files[root + binding["path"]], binding))
    require(catalog["version"] == 1 and catalog["projectId"] == project and
            catalog["target"] == target and catalog["owner"] == binding["owner"], "catalog identity")
    records = catalog["members"]
    unique(row["name"] for row in records)
    members = {row["name"]: checked_bytes(files[root + row["name"]], row) for row in records}
    mapping = "00000000000000000000000000003000"
    index = json.loads(members["Input/Index.json"])
    expected = [{"id": mapping, "priority": 0}]
    require(index["version"] == 1 and index["initialMappings"] == expected and
            entry["startup"]["initialMappings"] == expected, "mapping activation")
    action, = index["entries"]
    require(action["id"] == mapping and action["path"] == f"Input/{mapping}.input.recipe", "input index")
    products = catalog["products"]
    unique(row["member"] for row in products)
    require(set(members) == {"Input/Index.json"} | {row["member"] for row in products}, "package index")
    require(len({row["asset"] for row in products}) == len(products), "duplicate product")
    meshes, textures = set(), set()
    for product in products:
        name = product["member"]
        data = members[name]
        require(product["subId"] == 0 and data, "non-primary product")
        if product["kind"] == "Texture":
            require(product["encoding"] == "ktx" and data.startswith(b"\xabKTX 11\xbb\r\n\x1a\n")
                    and len(data) > 68 and struct.unpack_from("<I", data, 64)[0] == len(data) - 68, "KTX payload")
            rejected("member bytes", lambda: checked_bytes(bytes([data[0] ^ 1]) + data[1:],
                     next(row for row in records if row["name"] == name)))
            textures.add(product["key"])
        elif product["kind"] == "Mesh":
            require(product["encoding"] == "geometry-tf" and data.startswith(b"GeometryTF")
                    and len(data) > 384, "whole mesh")
            meshes.add(product["key"])
        elif product["kind"] == "InputMapping":
            require(product["asset"] == mapping and name == action["path"], "mapping product")
    require(meshes == {"/Game/meshes/wall.gltf", "/Game/meshes/right-panel.gltf"} and
            textures == {"/Game/textures/tile.png", "/Game/textures/brick.png"}, "OriginGame product set")
    require(any(p["kind"] == "InputMapping" for p in products) and
            any(p["kind"] == "Scene" and p["key"] == "/Game/scenes/origin.scene" for p in products), "startup")


def check_shaders(files, platform, tool):
    shaders = {path for path in files if path.startswith("CompiledShaders/")}
    if platform == "iOS" and tool == "unavailable":
        require(not shaders, "unexpected Metal bytecode without compiler")
        return "Metal compiler unavailable, no bytecode"
    android = platform == "Android"
    prefix = "CompiledShaders/ANDROID_VULKAN/" if android else "CompiledShaders/IOS/"
    names = {"TVBClear.comp", "TVBBins.comp", "TVBFilter.comp", "TVBRaster.comp",
             "TVBFullscreen.vert", "TVBDepth.frag", "TVBShade.frag"}
    require({prefix + name + ("" if android else ".metal") for name in names} <= shaders, "TVB2 bytecode")
    for path in shaders:
        data = files[path]
        require(data.startswith(b"@FSL") and (b"\x03\x02\x23\x07" if android else b"MTLB") in data,
                f"invalid FSL bytecode {path}")
    return f"FSL bytecode={len(shaders)}"


def read_apk(latest, members, inspect_path=None):
    apk = Path(latest["apk"])
    require(digest(apk.read_bytes()) == latest["apkSha256"], "APK digest")
    with zipfile.ZipFile(apk) as archive:
        paths = [entry.filename for entry in archive.infolist() if not entry.is_dir()]
        unique(paths)
        if inspect_path:
            for path in paths:
                if not path.startswith(("assets/", "lib/")):
                    inspect_path(path)
        names = {row["path"]: ("" if row["native"] else "assets/") + row["path"] for row in members}
        mismatch = set(names.values()) ^ {p for p in paths if p.startswith(("assets/", "lib/"))}
        require(not mismatch, f"APK member set {sorted(mismatch)}")
        return {name: archive.read(path) for name, path in names.items()}


def check_apk(latest, members, mode, tool):
    files = read_apk(latest, members)
    prefix = "lib/arm64-v8a/"
    host = prefix + "libPanguPackagedGame.so"
    for path in [name for name in files if name.startswith("lib/")]:
        require(path.startswith(prefix), "unexpected ABI")
        args = [tool, "--file-headers", "--needed-libs"]
        if path == host:
            args.append("--dyn-symbols")
        output = subprocess.check_output(args + ["-"], input=files[path]).decode()
        require("Machine: EM_AARCH64" in output, "ELF architecture")
        dependencies = set(re.findall(r"^  (lib[\w.+-]+\.so)$", output, re.MULTILINE))
        for lib in dependencies:
            if lib.startswith("libPangu") or lib == "libc++_shared.so":
                require(prefix + lib in files, f"missing dependency {lib}")
        if path == host:
            require("ANativeActivity_onCreate" in output and b"stage-provider-released" in files[path],
                    "NativeActivity observation")
            require(("libPanguEngineHost.so" in dependencies) == (mode == "Modular"), "linkage")
    require(host in files and prefix + "libc++_shared.so" in files, "native package")
    return files


def android_runtime_links(commands, producer, files):
    libraries = {Path(name).name for name in files if name.startswith("lib/arm64-v8a/libPangu")}
    libraries -= {"libPanguPackagedGame.so", "libPanguGame-OriginGame.so"}
    for library in sorted(libraries):
        target = "Bin/" + library
        if library == "libPanguRenderer.so":
            # 同一生产图还有不含 Swappy 的 Renderer，须按消费图实际复制的源文件选择。
            copies = [row for row in commands
                      if row["output"].replace("\\", "/") == "AndroidRuntime/" + library]
            require(len(copies) == 1, "missing or ambiguous Android Renderer copy")
            source = copies[0]["file"].replace("\\", "/")
            require(source in copies[0]["command"].replace("\\", "/"), "Renderer copy input")
            target = Path(source).relative_to(producer[0]["directory"]).as_posix()
            require(re.fullmatch(r"Bin/Swappy/[a-f0-9]+/libPanguRenderer\.so", target), source)
        yield producer, target, " -shared "


def check_links(path, mode, platform, files, engine_links):
    require(path is not None, "missing Ninja link commands")
    commands = json.loads(Path(path).read_bytes())
    host = "Lib/libPanguPackagedGame.so"
    business = "Bin/libPanguGame-OriginGame.so" if mode == "Modular" else "Lib/libOriginGame.a"
    if platform == "iOS":
        host = "Generated/AssetStage/Native/Bin/OriginGame.app/OriginGame"
        business = "libPanguGame-OriginGame.dylib" if mode == "Modular" else "libOriginGame.a"
    targets = [(commands, host, business), (commands, business, "OriginGameModule.cpp.o")]
    if platform == "Android":
        producer = json.loads(Path(engine_links).read_bytes())
        require(producer, "empty Android producer graph")
        targets.extend(android_runtime_links(commands, producer, files))
    expanded = []
    for graph, target, required in targets:
        # Ninja 同时列出归档本身和同名 phony 别名，只有实际命令能证明最终链接输入。
        matching = [row["command"].replace("\\", "/") for row in graph
                    if row["command"].strip() and ("/" + row["output"].replace("\\", "/")).endswith("/" + target)]
        require(len(matching) == 1, f"missing or ambiguous link command for {target}")
        command = matching[0]
        require(not re.search(r'@(?!(?:rpath|loader_path|executable_path)\b)', command),
                f"unexpanded link response file for {target}")
        require(target in command and required in command, f"unexpected link inputs for {target}")
        require(not HOST_TOOLS.search(command), f"host tool linked into {target}")
        expanded.append(command)
    return expanded


def main(latest_path, project, platform, mode, previous_path, tool, links, inventory, engine_links=None):
    latest = json.loads(Path(latest_path).read_bytes())
    batch = latest["batch"]
    configuration = "debug" if platform == "Android" else "release"
    target = f"{platform}-arm64-{configuration}-{mode}".lower()
    receipt = json.loads(Path(latest["receipt"]).read_bytes())
    manifest = read_manifest(receipt, batch, target, project)
    previous = json.loads(Path(previous_path).read_bytes())
    rejected("stale receipt", lambda: read_manifest(previous, batch, target, project))
    members = manifest["members"]
    if platform == "Android":
        files = check_apk(latest, members, mode, tool)
        business = "lib/arm64-v8a/libPanguGame-OriginGame.so"
    else:
        # CheckIOSBundle 另用 otool 核对最终 Mach-O 和所有 @rpath 依赖。
        root = Path(latest["appRoot"])
        files = {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}
        business = "Frameworks/libPanguGame-OriginGame.dylib"
    unique(files)
    commands = check_links(links, mode, platform, files, engine_links)
    rejected("duplicate member", lambda: unique([*files, "Current.json"]))
    require(set(files) == {row["path"] for row in members}, "physical manifest")
    for row in members:
        path = row["path"]
        checked_bytes(files[path], row)
        require(not HOST_TOOLS.search(path), "host tool in package")
    require((business in files) == (mode == "Modular"), "business library")
    check_catalog(files, target, project)
    rejected("wrong target", lambda: check_catalog(files, target + "-wrong", project))
    shaders = check_shaders(files, platform, tool)
    evidence = {"mode": platform, "projectId": project, "batch": batch, "target": target, "links": commands}
    for field in (("apk", "apkSha256") if platform == "Android" else ("appRoot",)):
        evidence[field] = latest[field]
    Path(inventory).write_text(json.dumps(evidence), encoding="utf-8")
    print(f"verified {batch} {target} {len(files)} members, two KTX and two meshes, {shaders}, "
          "rejected duplicate, wrong target, corrupt texture and stale receipt")


if __name__ == "__main__":
    main(*sys.argv[1:])
