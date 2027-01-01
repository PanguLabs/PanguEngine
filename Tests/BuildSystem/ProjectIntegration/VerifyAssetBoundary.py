"""从最终分发物核对 OriginGame 的资产、工具边界及跨批次确定性。"""
import argparse
import contextlib
import io
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest
import zipfile

from VerifyMobileOrigin import HOST_TOOLS, digest, read_apk, read_manifest, require, unique


PRIVATE = re.compile(
    r"(^|/)(Assets|DerivedDataCache|DDC|Cache|Batches|Payload|Editor|Backups?|"
    r"Staged|preparing\.json|StageReceipt\.json|"
    r"AssetStage\.json|deployment\.json|inputs\.json|[^/]*-data\.bin)(/|$)"
    r"|\.(meta|png|jpe?g|gltf|glb|scene|prefab|material|input|schema|toml|bak|backup|tmp|cache)(\.json)?$",
    re.IGNORECASE)


def inspect_path(path):
    require(not HOST_TOOLS.search(path) and not PRIVATE.search(path), f"private file {path}")


def check_bytes(path, data, record):
    require(len(data) == record["size"] and digest(data) == record["sha256"], f"size or digest {path}")


def read_tree(root):
    paths = {}
    for path in root.rglob("*"):
        require(not path.is_symlink(), f"symbolic link {path}")
        if path.is_file():
            paths[path.relative_to(root).as_posix()] = path.read_bytes()
    unique(paths)
    return paths


def check_assets(files, manifest, receipt):
    desktop = manifest["layout"] == "desktop"
    root = (f"Versions/{receipt['batch']}/" if desktop else "") + "CompiledAssets"
    entry = json.loads(files["Current.json"])
    require(entry == manifest["entry"] and entry["root"] == root and entry["version"] == 1,
            "Current.json differs from manifest entry")
    if desktop:
        require(entry["revision"] == receipt["revision"], "Current.json revision")
    binding, = entry["catalogs"]
    require(binding["owner"] == "Project" and binding["path"] == "Catalog.json", "catalog binding")
    name = root + "/Catalog.json"
    check_bytes(name, files[name], binding)
    require(binding["sha256"] == manifest["catalogHashes"]["Project"], "Catalog.json digest")
    catalog = json.loads(files[name])
    require(catalog["version"] == 1 and catalog["owner"] == "Project", "Catalog.json identity")
    for path, doc in (("Current.json", entry), (name, catalog)):
        require(doc["target"] == manifest["target"] and doc["projectId"] == manifest["projectId"],
                f"wrong project or target {path}")
    unique(row["name"] for row in catalog["members"])
    members = {row["name"]: row for row in catalog["members"]}
    actual = {path[len(root) + 1:] for path in files if path.startswith(root + "/")}
    mismatch = actual ^ (set(members) | {"Catalog.json"})
    require(not mismatch, f"Catalog.json member set {sorted(mismatch)}")
    for member, row in members.items():
        path = root + "/" + member
        check_bytes(path, files[path], row)
    products = catalog["products"]
    unique(row["member"] for row in products)
    blocks = {row["member"] for row in products}
    index = "Input/Index.json"
    require(index not in blocks and blocks | {index} == set(members), "Input/Index.json product collision")
    require(len({p["asset"] for p in products}) == len(products), "duplicate primary product")
    actions = json.loads(files[root + "/" + index])
    require(actions["initialMappings"] == entry["startup"]["initialMappings"], "Input/Index.json startup")
    require(sorted((a["id"], a["path"]) for a in actions["entries"]) ==
            sorted((p["asset"], p["member"]) for p in products if p["kind"] == "InputMapping"),
            "Input/Index.json mappings")
    for product in products:
        path = root + "/" + product["member"]
        require(product["subId"] == 0 and files[path], f"invalid primary product {path}")
        if product["kind"] == "Texture":
            encoding, magic = ("dds", b"DDS ") if desktop else ("ktx", b"\xabKTX 11\xbb\r\n\x1a\n")
            require(product["encoding"] == encoding and files[path].startswith(magic), f"wrong texture {path}")


def stable_assets(manifest):
    # Catalog 摘要覆盖其原始字节。只剥离每次发布变化的版本根，保留成员全名、大小和摘要。
    prefix = manifest["entry"]["root"] + "/"
    return sorted((row["path"][len(prefix):], row["size"], row["sha256"])
                  for row in manifest["members"] if row["path"].startswith(prefix))


def verify(receipt, inventory, previous):
    mode, target, project = inventory["mode"], inventory["target"], inventory["projectId"]
    require(mode in ("desktop", "Android", "iOS"), "unknown mode")
    platform = target.split("-")[0]
    require(platform in (("windows", "linux", "macos") if mode == "desktop" else (mode.lower(),)),
            f"unexpected target {target}")
    layout = "desktop" if mode == "desktop" else "bundle"
    manifest = read_manifest(receipt, inventory["batch"], target, project, layout)
    links = inventory["links"]
    require(isinstance(links, list) and links, "missing link inputs")
    for command in links:
        match = HOST_TOOLS.search(command)
        require(command.strip() and not match, f"invalid link input {command}")
    if mode == "Android":
        files = read_apk(inventory, manifest["members"], inspect_path)
    else:
        files = read_tree(Path(receipt["deploymentRoot"] if mode == "desktop" else inventory["appRoot"]))
    for path in files:
        inspect_path(path)
    expected = {row["path"] for row in manifest["members"]}
    if layout == "desktop":
        expected.add("Current.json")
        # 这些发布标记不属于 Stage Payload，不能因此放行任意隐藏文件。
        markers = {".pangu-cook.lock": "", ".pangu-support": f"{project}/{target}/[a-f0-9]{{64}}",
                   f"Versions/{receipt['batch']}/.pangu-version": "[a-f0-9]{128}"}
        for path, pattern in markers.items():
            if path in files:
                require(re.fullmatch(pattern, files[path].decode()), f"invalid marker {path}")
                expected.add(path)
    mismatch = expected ^ set(files)
    require(not mismatch, f"deployment members {sorted(mismatch)}")
    for row in manifest["members"]:
        check_bytes(row["path"], files[row["path"]], row)
    check_assets(files, manifest, receipt)
    if previous:
        old = json.loads(previous.read_bytes())
        require(old["batch"] != receipt["batch"], "reused batch")
        baseline = read_manifest(old, old["batch"], target, project, layout)
        require(stable_assets(manifest) == stable_assets(baseline), "Catalog.json or asset digests changed")


def run(receipt, inventory, previous=None):
    evidence = {}
    try:
        data = json.loads(inventory.read_bytes())
        require(isinstance(data, dict), "inventory must be a JSON object")
        evidence = data
        verify(json.loads(receipt.read_bytes()), evidence, previous)
    except (ValueError, KeyError, TypeError, OSError, AttributeError, zipfile.BadZipFile) as error:
        print(f"{receipt} mode={evidence.get('mode')} batch={evidence.get('batch')} "
              f"target={evidence.get('target')}: {error}", file=sys.stderr)
        return 1
    print(f"verified asset boundary {evidence['target']} batch={evidence['batch']}")
    return 0


class BoundaryTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.base = Path(directory.name)
        self.identity = dict(batch="new", projectId="project", target="windows-x64-release-modular")
        self.root = "Versions/new/CompiledAssets"
        self.assets = {"Input/Index.json": json.dumps(dict(entries=[], initialMappings=[])).encode(),
                       "Textures/tile.tex": b"DDS test"}
        self.support = {"CompiledShaders/Graph.vert": b"@FSL", "gpu.cfg": b"config"}
        self.product = dict(asset="tile", kind="Texture", member="Textures/tile.tex", encoding="dds", subId=0)

    def sample(self, batch="new", link="PanguAsset.lib"):
        def record(data):
            return dict(sha256=digest(data), size=len(data))

        identity = dict(projectId="project", target=self.identity["target"], version=1)
        catalog = json.dumps(dict(**identity, owner="Project", products=[self.product], members=[
            dict(name=name, **record(data)) for name, data in self.assets.items()])).encode()
        binding = dict(owner="Project", path="Catalog.json", **record(catalog))
        entry = dict(**identity, root=self.root, revision=1, catalogs=[binding], startup=dict(initialMappings=[]))
        deploy = self.base / "Stage"
        files = {self.root + "/" + path: data for path, data in self.assets.items()}
        files.update(self.support)
        files[self.root + "/Catalog.json"] = catalog
        for path, data in files.items():
            (deploy / path).parent.mkdir(parents=True, exist_ok=True)
            (deploy / path).write_bytes(data)
        (deploy / "Current.json").write_text(json.dumps(entry))
        manifest = self.base / "deployment.json"
        manifest.write_bytes(json.dumps(dict(**self.identity, layout="desktop", entry=entry,
            catalogHashes=dict(Project=digest(catalog)), members=[
                dict(path=name, **record(data)) for name, data in files.items()])).encode())
        receipt, inventory = self.base / "receipt.json", self.base / "inventory.json"
        receipt.write_text(json.dumps(dict(batch="new", projectId="project", targetId=identity["target"],
            revision=1, deploymentRoot=str(deploy), manifestPath=str(manifest), manifestHash=digest(manifest.read_bytes()))))
        inventory.write_text(json.dumps(dict(self.identity, mode="desktop", batch=batch, links=[link])))
        with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            return run(receipt, inventory)

    def test_rejects_leaks(self):
        self.assertEqual(self.sample(), 0)
        for tool in ("PanguSceneEditor.lib", "ForgeAssetPipelineCmd.exe", "PanguAssetTools.lib",
                     "PanguProjectBuildLauncher.exe"):
            with self.subTest(tool=tool):
                self.assertNotEqual(self.sample(link=tool), 0)
        for path in ("Editor/tool.dll", "wall.gltf", "origin.scene", "tile.png.meta", "DerivedDataCache/item",
                     "Backup/file", "CompiledShaders/bad.bak"):
            with self.subTest(path=path):
                self.support[path] = b"leak"
                self.assertNotEqual(self.sample(), 0)
                del self.support[path]
                (self.base / "Stage" / path).unlink()
        self.assets["Textures/tile.tex"] = b"\xabKTX 11\xbb\r\n\x1a\n"
        self.product["encoding"] = "ktx"
        self.assertNotEqual(self.sample(), 0)

    def test_rejects_stale_receipt(self):
        self.assertEqual(self.sample(), 0)
        self.assertNotEqual(self.sample(batch="other"), 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--receipt", type=Path)
    parser.add_argument("--inventory", type=Path)
    parser.add_argument("--previous-receipt", type=Path)
    args = parser.parse_args()
    if args.self_test:
        unittest.main(argv=[sys.argv[0]])
    if not args.receipt or not args.inventory:
        parser.error("--receipt and --inventory required")
    sys.exit(run(args.receipt, args.inventory, args.previous_receipt))
