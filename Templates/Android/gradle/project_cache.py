"""在 Gradle 初始化前隔离任务历史，避免切换项目时清理另一项目的 APK。"""

from pathlib import Path
import os
import subprocess
import sys


def main(command: list[str]) -> int:
    arguments = command[command.index("-jar") + 2 :]
    properties = {}
    for key in ("panguProject", "panguLinkMode", "panguMeshTransform", "panguIndexedMesh"):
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
        root = project / "Build" / "Android" / "Gradle" / mode
    else:
        engine = Path(__file__).resolve().parents[3]
        root = engine / "Build" / "Android" / "Tests" / "NativeActivity" / "Gradle" / mode
        if properties.get("panguMeshTransform") == "true":
            root /= "MeshTransform"
        elif properties.get("panguIndexedMesh") == "true":
            root /= "IndexedMesh"
    if not any(arg == "--project-cache-dir" or arg.startswith("--project-cache-dir=") for arg in arguments):
        command.extend(("--project-cache-dir", str(root / "GradleCache")))
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
