"""在 Gradle 初始化前隔离任务历史，避免切换项目时清理另一项目的 APK。"""

from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys


def cache_key(project: Path, policy: Path | None, mode: str, explicit: bool) -> str:
    # Gradle 在脚本执行前打开任务历史。此处仅预测缓存位置，脚本用 C++ 的实际选择复核。
    identity = [project.as_posix(), policy.as_posix() if policy else None,
                "explicit" if explicit else "auto", mode, "Android-arm64-v8a"]
    return hashlib.sha256(json.dumps(identity).encode()).hexdigest()[:20]


def describe_project(project: Path, mode: str, explicit: str) -> None:
    engine = Path(__file__).resolve().parents[3]
    result = subprocess.run(
        ["cmake", f"-Dmanifest={project / 'Project.toml'}", f"-Dpolicy={explicit}",
         "-P", str(Path(__file__).with_name("SelectProject.cmake"))],
        check=True, stdout=subprocess.PIPE, encoding="utf-8",
    )
    descriptions = [line.removeprefix("-- PanguProject=") for line in result.stdout.splitlines()
                    if line.startswith("-- PanguProject=")]
    if len(descriptions) != 1:
        raise SystemExit(f"Missing project selection in {engine}: {result.stdout}")
    [description] = json.loads(descriptions[0])
    selected = Path(description["assetPolicy"]) if description["assetPolicy"] else None
    description["cacheKey"] = cache_key(project, selected, mode, bool(explicit))
    print(json.dumps(description))


def main(command: list[str]) -> int:
    arguments = command[command.index("-jar") + 2 :]
    properties = {}
    for key in ("panguProject", "panguLinkMode", "panguAssetStageRequest"):
        value = os.environ.get("ORG_GRADLE_PROJECT_" + key)
        if value is not None:
            properties[key] = value
    command_properties = {}
    tokens = iter(arguments)
    for token in tokens:
        if token.startswith("-Dorg.gradle.project."):
            name, separator, value = token.removeprefix("-Dorg.gradle.project.").partition("=")
            if separator:
                properties[name] = value
        elif token in ("-P", "--project-prop"):
            name, _, value = next(tokens, "").partition("=")
            command_properties[name] = value
        elif token.startswith(("-P", "--project-prop=")):
            name, _, value = token.removeprefix("-P").removeprefix("--project-prop=").partition("=")
            command_properties[name] = value
    properties.update(command_properties)
    mode = properties.get("panguLinkMode", "Monolithic")
    if mode not in ("Monolithic", "Modular"):
        raise SystemExit("panguLinkMode must be Monolithic or Modular")
    if "panguProject" in properties:
        project = Path(properties["panguProject"])
        if not project.is_absolute():
            raise SystemExit("panguProject must be an absolute project or manifest path")
        project = project.resolve()
        if project.name == "Project.toml":
            project = project.parent
        requested = properties.get("panguAssetStageRequest")
        candidate = Path(requested).resolve() if requested else project / "AssetStage.json"
        key = cache_key(project, candidate if candidate.is_file() else None, mode, bool(requested))
        cache = project / "Build" / "Android" / "Gradle" / mode / "GradleCache" / key
    else:
        engine = Path(__file__).resolve().parents[3]
        cache = engine / "Build" / "Android" / "Tests" / "PresentationCheck" / "Gradle" / mode / "GradleCache"
    if not any(arg == "--project-cache-dir" or arg.startswith("--project-cache-dir=") for arg in arguments):
        command.extend(("--project-cache-dir", str(cache)))
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    if sys.argv[1] == "--describe":
        describe_project(Path(sys.argv[2]).resolve(), sys.argv[3], sys.argv[4])
    else:
        sys.exit(main(sys.argv[1:]))
