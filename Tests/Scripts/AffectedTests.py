"""Isolation and parity tests for affected test selection."""

import errno
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from types import SimpleNamespace

SOURCE = Path(__file__).resolve().parents[2]
GIT_CASES = json.loads(
    (Path(__file__).parent / "Affected/GitCases.json").read_text(encoding="utf-8-sig")
)


class GitSnapshot(unittest.TestCase):
    def setUp(self):
        test_root = os.environ.get("PANGU_AFFECTED_TEST_ROOT")
        if test_root:
            Path(test_root).mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(prefix="pangu affected-", dir=test_root)
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.env = os.environ.copy()
        self.env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
        # Git Bash invokes a native Git and forwards the Windows drive path.
        self.env.update(
            SNAPSHOT_ROOT=self.root.as_posix(),
            SNAPSHOT_SH=(SOURCE / "Scripts/affected-git.sh").as_posix(),
            SNAPSHOT_PS=(SOURCE / "Scripts/affected-git.ps1").as_posix(),
        )
        bash = os.environ.get("PANGU_AFFECTED_TEST_BASH")
        if not bash and os.name == "nt":
            git = shutil.which("git")
            if git:
                candidate = Path(git).resolve().parent.parent / "bin/bash.exe"
                if candidate.exists():
                    bash = str(candidate)
        self.shells = {
            "bash": bash or shutil.which("bash"),
        }
        if os.name == "nt":
            self.shells["powershell"] = shutil.which("powershell")
        self.git("init", "-q", "-b", "main")
        self.git("config", "user.name", "Affected Test")
        self.git("config", "user.email", "affected@example.invalid")
        self.git("config", "core.autocrlf", "false")
        self.git("config", "core.quotePath", "false")
        self.write(GIT_CASES["modified"], "base\n")
        self.write("unchanged.txt", "same\n")
        self.write(".gitignore", "ignored\n")
        self.commit("base")

    def git(self, *args, check=True):
        result = subprocess.run(
            ["git", "-C", self.root, *args],
            env=self.env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        if check:
            self.assertEqual(result.returncode, 0, result.stderr)
        return result

    def write(self, path, content):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content.encode("utf-8"))

    def commit(self, message):
        self.git("add", "-A")
        self.git("commit", "-qm", message)
        return self.oid("HEAD")

    def oid(self, revision):
        return self.git("rev-parse", revision).stdout.decode("ascii").strip()

    def invoke(self, shell, tier, base=None, docs=False, snapshot_override=None):
        executable = self.shells[shell]
        self.assertIsNotNone(executable, shell)
        env = dict(self.env, SNAPSHOT_TIER=tier)
        if base is not None:
            env.update(SNAPSHOT_BASE=base, SNAPSHOT_HAS_BASE="1")
        if snapshot_override is not None:
            env["SNAPSHOT_OVERRIDE"] = snapshot_override
        if shell == "bash":
            code = r'''
set -euo pipefail
source "$SNAPSHOT_SH" || exit 1
args=("$SNAPSHOT_ROOT" "$SNAPSHOT_TIER")
if [[ ${SNAPSHOT_HAS_BASE:-0} == 1 ]]; then args+=("$SNAPSHOT_BASE"); fi
'''
            if docs:
                code += 'value=$(get_affected_snapshot "${args[@]}") || exit 2\n'
                code += 'value=${SNAPSHOT_OVERRIDE:-$value}\n'
                code += 'test_affected_docs_only "$SNAPSHOT_ROOT" "$value"\n'
            else:
                code += 'get_affected_snapshot "${args[@]}"'
            command = [executable, "-c", code]
        else:
            code = r'''
$ErrorActionPreference = 'Stop'
. $env:SNAPSHOT_PS
$argsForSnapshot = @{Root=$env:SNAPSHOT_ROOT; Tier=$env:SNAPSHOT_TIER}
if ($env:SNAPSHOT_HAS_BASE) { $argsForSnapshot.Base = [string]$env:SNAPSHOT_BASE }
'''
            if docs:
                code += '$value = @(Get-AffectedSnapshot @argsForSnapshot)\n'
                code += 'if ($env:SNAPSHOT_OVERRIDE) { $value = $env:SNAPSHOT_OVERRIDE.Split([char]10) }\n'
                code += 'if (Test-AffectedDocsOnly $env:SNAPSHOT_ROOT $value) { exit 0 }; exit 1'
            else:
                code += 'Get-AffectedSnapshot @argsForSnapshot'
            command = [executable, "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", code]
        return subprocess.run(command, env=env, capture_output=True, check=False)

    def snapshot(self, tier="fast", base=None):
        outputs = []
        for shell in self.shells:
            result = self.invoke(shell, tier, base)
            self.assertEqual(result.returncode, 0, (shell, result.stderr))
            outputs.append(result.stdout.decode("ascii").splitlines())
        self.assertTrue(all(output == outputs[0] for output in outputs), outputs)
        header, *rows, trailer = outputs[0]
        version, branch, head, strategy, base_oid = header.split("\t")
        self.assertEqual(version, "v1")
        self.assertEqual(trailer, f"end\t{len(rows)}")
        records = {}
        previous = b""
        for row in rows:
            status, encoded = row.split("\t")
            path = bytes.fromhex(encoded)
            self.assertGreater(path, previous)
            records[os.fsdecode(path)] = status
            previous = path
        return SimpleNamespace(
            branch=branch if branch == "detached" else bytes.fromhex(branch).decode(),
            head=head, strategy=strategy, base=base_oid, paths=set(records), records=records,
        )

    def rejects(self, tier, base=None, diagnostic=None):
        for shell in self.shells:
            with self.subTest(shell=shell, base=base):
                result = self.invoke(shell, tier, base)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, b"")
                if diagnostic is not None:
                    self.assertIn(diagnostic, result.stderr)

    def test_baselines_and_net_worktree(self):
        fork = self.oid("HEAD")
        self.git("checkout", "-q", "-b", GIT_CASES["branch"])
        self.write(GIT_CASES["committed"], "branch")
        head = self.commit("branch")
        self.git("checkout", "-q", "main")
        self.write("main-only", "main")
        tracking = self.commit("main")
        self.git("update-ref", "refs/remotes/origin/main", tracking)
        self.git("checkout", "-q", GIT_CASES["branch"])
        self.write(GIT_CASES["staged"], "staged")
        self.git("add", "--", GIT_CASES["staged"])
        self.write(GIT_CASES["modified"], "edited")
        self.write(GIT_CASES["untracked"], "new")
        self.write("ignored", "not an input")
        work = {GIT_CASES[key] for key in ("staged", "modified", "untracked")}
        fast = self.snapshot()
        self.assertEqual((fast.base, fast.head, fast.strategy), (head, head, "head"))
        self.assertEqual(fast.branch, "refs/heads/topic")
        self.assertEqual(fast.paths, work)
        precommit = self.snapshot("precommit")
        self.assertEqual(precommit.paths, work | {GIT_CASES["committed"]})
        self.assertEqual((precommit.base, precommit.strategy), (fork, "merge-base"))
        explicit = self.snapshot("fast", "origin/main")
        self.assertEqual((explicit.base, explicit.strategy), (tracking, "explicit"))
        self.assertEqual(explicit.records["main-only"], "D")

    def test_merge_and_detached(self):
        self.git("checkout", "-qb", "topic")
        self.write("topic.txt", "topic")
        self.commit("topic")
        self.git("checkout", "-q", "main")
        self.write("main.txt", "main")
        base = self.commit("main")
        self.git("checkout", "-q", "topic")
        self.git("merge", "-q", "--no-edit", "main")
        merged = self.oid("HEAD")
        self.git("checkout", "-q", "--detach", merged)
        result = self.snapshot("precommit")
        self.assertEqual((result.branch, result.head, result.base), ("detached", merged, base))
        self.assertEqual(result.records, {"topic.txt": "A"})

    def test_restore_and_recreate_with_clean_attributes(self):
        self.write(".gitattributes", "unchanged.txt text\n")
        self.commit("attributes")
        self.write(GIT_CASES["modified"], "staged")
        self.git("add", "--", GIT_CASES["modified"])
        self.write(GIT_CASES["modified"], "base\n")
        self.git("rm", "-q", "--", "unchanged.txt")
        self.write("unchanged.txt", "same\r\n")
        self.assertEqual(self.snapshot().paths, set())
        self.write("unchanged.txt", "different\r\n")
        self.assertEqual(self.snapshot().records, {"unchanged.txt": "M"})

    def test_rename_and_raw_paths(self):
        new = "new name"
        self.git("mv", "unchanged.txt", new)
        expected = {"unchanged.txt": "D", new: "A"}
        if os.name != "nt":
            self.write(GIT_CASES["newline"], "new")
            expected[GIT_CASES["newline"]] = "U"
        self.assertEqual(self.snapshot().records, expected)

    @unittest.skipUnless(sys.platform.startswith("linux"), "原始非 UTF-8 路径在 Linux 验证")
    def test_non_utf8_path_bytes(self):
        name = b"raw-\xff.cpp"
        with open(os.fsencode(self.root) + b"/" + name, "wb") as path:
            path.write(b"new")
        self.assertEqual(self.snapshot().records, {os.fsdecode(name): "U"})

    @unittest.skipIf(os.name == "nt", "符号链接和执行位在 POSIX 文件系统验证")
    def test_recreated_file_mode_and_symlink(self):
        self.git("rm", "-q", "--", "unchanged.txt")
        self.write("unchanged.txt", "same\n")
        (self.root / "unchanged.txt").chmod(0o755)
        self.assertEqual(self.snapshot().records, {"unchanged.txt": "M"})
        (self.root / "unchanged.txt").unlink()
        (self.root / "unchanged.txt").symlink_to(GIT_CASES["modified"])
        self.assertEqual(self.snapshot().records, {"unchanged.txt": "T"})

    def test_document_whitelist_preserves_snapshot_paths(self):
        self.write("README.md", "readme")
        self.write("docs/nested/guide.md", "guide")
        self.write("wiki/start.md", "start")
        self.assertEqual(self.snapshot().paths, {"README.md", "docs/nested/guide.md", "wiki/start.md"})
        for shell in self.shells:
            result = self.invoke(shell, "fast", docs=True)
            self.assertEqual(result.returncode, 0, (shell, result.stderr))
        self.write("Tests/input.md", "fixture")
        for shell in self.shells:
            result = self.invoke(shell, "fast", docs=True)
            self.assertEqual(result.returncode, 1, (shell, result.stderr))
            self.assertEqual(result.stderr, b"")

    def test_document_directory_replacement_is_not_ordinary(self):
        self.write("docs/guide.md", "guide")
        self.commit("docs")
        self.git("rm", "-q", "--", "docs/guide.md")
        self.write("docs/guide.md/child.md", "child")
        self.assertEqual(self.snapshot().records, {"docs/guide.md": "T", "docs/guide.md/child.md": "U"})
        for shell in self.shells:
            result = self.invoke(shell, "fast", docs=True)
            self.assertEqual(result.returncode, 1, (shell, result.stderr))
            self.assertEqual(result.stderr, b"")

    def test_document_precheck_rejects_unknown_snapshot_records(self):
        head = self.oid("HEAD")
        header = f"v1\tdetached\t{head}\thead\t{head}"
        for shell in self.shells:
            for record in ("X\t524541444d452e6d64", "M\t524541444d452e6d64\t"):
                result = self.invoke(
                    shell, "fast", docs=True, snapshot_override=f"{header}\n{record}\nend\t1",
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(b"invalid snapshot record", result.stderr)

    def test_invalid_commits(self):
        for base in GIT_CASES["invalidBases"]:
            self.rejects("fast", base)
        self.git("branch", "-m", "topic")
        self.rejects("precommit")
        self.git("checkout", "-q", "--orphan", "main")
        self.commit("unrelated")
        self.git("checkout", "-q", "topic")
        self.rejects("precommit")

    def test_explicit_ref_path_must_resolve_to_commit(self):
        self.write("folder^{commit}/file.txt", "tree")
        self.commit("tree with revision suffix in its name")
        self.assertEqual(self.git("cat-file", "-t", "HEAD:folder^{commit}").stdout, b"tree\n")
        self.rejects("fast", "HEAD:folder", b"base object is not a commit")

    def test_index_flags_cannot_hide_worktree_changes(self):
        for flag in ("assume-unchanged", "skip-worktree"):
            with self.subTest(flag=flag):
                self.git("update-index", f"--{flag}", "--", "unchanged.txt")
                try:
                    self.write("unchanged.txt", f"hidden by {flag}")
                    self.rejects("fast", diagnostic=b"index hides worktree changes")
                finally:
                    self.git("update-index", f"--no-{flag}", "--", "unchanged.txt")
                    self.write("unchanged.txt", "same\n")

    def test_multiple_merge_bases(self):
        fork = self.oid("HEAD")
        self.write("main-only", "main")
        main = self.commit("main")
        self.git("checkout", "-qb", "topic", fork)
        self.write("topic-only", "topic")
        topic = self.commit("topic")
        self.git("merge", "-q", "--no-edit", main)
        self.git("checkout", "-q", "main")
        self.git("merge", "-q", "--no-edit", topic)
        self.git("checkout", "-q", "topic")
        self.rejects("precommit")

    def test_conflict(self):
        self.git("checkout", "-qb", "topic")
        self.write("unchanged.txt", "topic")
        self.commit("topic")
        self.git("checkout", "-q", "main")
        self.write("unchanged.txt", "main")
        self.commit("main")
        self.assertNotEqual(self.git("merge", "topic", check=False).returncode, 0)
        self.rejects("fast", diagnostic=b"unresolved conflicts")

    def test_dirty_submodule(self):
        self.git("-c", "protocol.file.allow=always", "submodule", "add", "-q", self.root.as_posix(), "sub")
        self.commit("submodule")
        self.write("sub/dirty", "new")
        self.assertEqual(self.snapshot().records, {"sub": "S"})


class GraphPublication(unittest.TestCase):
    def setUp(self):
        test_root = os.environ.get("PANGU_AFFECTED_TEST_ROOT")
        if test_root:
            Path(test_root).mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(prefix="pangu graph-", dir=test_root)
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name).resolve()
        self.fixture = root / "source with spaces"
        shutil.copytree(SOURCE / "Tests/Scripts/Affected/Graph", self.fixture)
        fixture_cmake = self.fixture / "cmake"
        (fixture_cmake / "Testing").mkdir(parents=True)
        for filename in (
            "ConfigureEngineRoot.cmake", "PanguBuildLauncher.cmake", "PanguBuildLayout.cmake",
            "PanguBuildTool.cmake", "PanguBuildLock.cmake", "Testing/AffectedGraph.cmake",
        ):
            shutil.copy2(SOURCE / "cmake" / filename, fixture_cmake / filename)
        self.driver = fixture_cmake / "ConfigureEngineRoot.cmake"
        (self.fixture / "Check; Space.cmake").write_text("# fixture\n", encoding="utf-8")
        (self.fixture / "Fixture Space.input").touch()
        (self.fixture / "runner").touch()
        self.rules = fixture_cmake / "Testing/AffectedRules.json"
        self.rules.write_text('{"version":1}', encoding="utf-8")
        shutil.copy2(SOURCE / "cmake/Testing/AffectedDocs.txt", self.rules.with_name("AffectedDocs.txt"))
        self.env = os.environ.copy()
        if sys.platform == "win32":
            platform_root = self.fixture / "Build/Windows"
            launcher_name = "PanguProjectBuildLauncher.exe"
        else:
            fixture_home = root / "fixture home"
            fixture_home.mkdir()
            self.env["HOME"] = str(fixture_home)
            platform = "macOS" if sys.platform == "darwin" else "Linux"
            platform_root = fixture_home / "PanguEngineBuild" / platform
            launcher_name = "PanguProjectBuildLauncher"
        self.graph = platform_root / "Tests/Engine"
        ninja = shutil.which("ninja")
        self.assertIsNotNone(ninja, "GraphPublication requires Ninja")
        self.ninja = Path(ninja).resolve()
        launcher_dir = self.graph / "BuildTools/PanguBuildTool/Launcher"
        launcher_dir.mkdir(parents=True)
        self.launcher = launcher_dir / launcher_name
        shutil.copy2(self.ninja, self.launcher)
        (launcher_dir / "NativeNinja.txt").write_text(self.ninja.as_posix(), encoding="utf-8")
        client = self.graph / ".cmake/api/v1/query/client-ide"
        client.mkdir(parents=True)
        (client / "codemodel-v2").touch()
        self.query = self.graph / ".cmake/api/v1/query/client-pangu-affected/query.json"
        self.manifest = self.graph / "Affected/Manifest.json"

    def configure(self, run_id="", kind="Editor", fresh="", fail=False, options=()):
        compiler = os.environ.get("PANGU_AFFECTED_TEST_CXX") or shutil.which("clang++")
        self.assertIsNotNone(compiler, "GraphPublication requires a Clang compiler")
        return subprocess.run(
            [
                os.environ.get("PANGU_AFFECTED_TEST_CMAKE", "cmake"),
                "-DtestGraph=ON",
                f"-DaffectedRunId={run_id}",
                f"-Dkind={kind}",
                "-Dconfig=Debug",
                "-Dmode=Modular",
                "-P",
                self.driver,
                "--",
                *([fresh] if fresh else []),
                "-S", self.fixture,
                "-G", "Ninja",
                f"-DCMAKE_MAKE_PROGRAM={self.launcher.as_posix()}",
                f"-DCMAKE_CXX_COMPILER={compiler}",
                f"-DPANGU_FIXTURE_CMAKE={SOURCE / 'cmake'}",
                f"-DPANGU_FIXTURE_NINJA={self.ninja.as_posix()}",
                f"-DPANGU_FIXTURE_PYTHON={sys.executable}",
                "-DBUILD_TESTING=ON",
                "-DCMAKE_BUILD_TYPE=Debug",
                f"-DPANGU_TARGET_KIND={kind}",
                "-DPANGU_LINK_MODE=Modular",
                f"-DFAIL_CONFIGURE={'ON' if fail else 'OFF'}",
                *options,
                "-B", self.graph,
            ],
            capture_output=True,
            text=True,
            env=self.env,
        )

    def published(self, run_id, **kwargs):
        result = self.configure(run_id, **kwargs)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(self.manifest.is_file(), "Current configuration did not publish Manifest.json")
        manifest = json.loads(self.manifest.read_bytes())
        self.assertEqual(manifest["runId"], run_id)
        return manifest

    def test_publication_preserves_area_catalog_and_other_client(self):
        result = self.configure()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        catalog = self.graph / "PanguTestAreas.txt"
        before = catalog.read_bytes()
        manifest = self.published("first")
        registrations = json.loads(Path(manifest["registrations"]).read_bytes())
        rows = {row["name"]: row for row in registrations["registrations"]}
        self.assertEqual(rows["CoreTests"]["tier"], "fast")
        self.assertEqual(rows["ScriptCheck"]["buildTargets"], ["Observer"])
        self.assertEqual(rows["ScriptCheck"]["inputs"], [
            (self.fixture / "Check; Space.cmake").as_posix(),
            (self.fixture / "Fixture Space.input").as_posix(),
        ])
        self.assertEqual(registrations["buildDependencies"], [
            {"area": "script", "tier": "precommit", "buildTargets": ["PrepareOnly"]}
        ])
        self.assertNotIn("PrepareOnly", rows)
        self.assertEqual(catalog.read_bytes(), before)
        index = json.loads(Path(manifest["index"]).read_bytes())
        self.assertIn("client-ide", index["reply"])
        self.assertEqual(
            index["reply"]["client-pangu-affected"]["query.json"]["client"]["runId"], "first"
        )

    def test_repeated_fresh_and_failed_configuration(self):
        self.published("first")
        first = self.published("repeat")
        latest = self.published("latest")
        self.assertEqual(first["inputs"], latest["inputs"])
        self.assertTrue(latest["previewComplete"])
        self.assertEqual(latest["globs"][0]["paths"], [(self.fixture / "Fixture Space.input").as_posix()])
        (self.fixture / "New Member.input").touch()
        switched = self.published("switch", kind="Game", fresh="--fresh")
        self.assertEqual(switched["kind"], "Game")
        index = json.loads(Path(switched["index"]).read_bytes())
        self.assertIn("client-ide", index["reply"])
        self.assertIn((self.fixture / "New Member.input").as_posix(), switched["globs"][0]["paths"])
        self.assertNotEqual(self.configure("failed", kind="Game", fail=True).returncode, 0)
        self.assertFalse(self.manifest.exists())
        self.assertTrue(Path(switched["index"]).is_file())
        self.assertTrue(Path(switched["registrations"]).is_file())
        self.published("recovered")
        self.assertEqual(self.configure().returncode, 0)
        self.assertFalse(self.manifest.exists())

    def test_missing_rules_disables_exact_preview(self):
        self.rules.unlink()
        self.assertFalse(self.published("no-rules")["previewComplete"])

    def test_unresolved_script_inputs_require_explicit_coverage(self):
        manifest = self.published("opaque-command")
        registrations = json.loads(Path(manifest["registrations"]).read_bytes())
        rows = {row["name"]: row for row in registrations["registrations"]}
        self.assertTrue(rows["ScriptCheck"]["inputsComplete"])
        self.assertFalse(rows["UnresolvedScript"]["inputsComplete"])
        self.assertFalse(rows["DynamicScript"]["inputsComplete"])
        self.assertFalse(rows["EmptyDeclaration"]["inputsComplete"])
        self.assertTrue(rows["DeclaredScript"]["inputsComplete"])
        self.assertIn((self.fixture / "runner").as_posix(), rows["DeclaredScript"]["inputs"])

    def test_launcher_implicit_fresh_and_ordinary_query_cleanup(self):
        self.published("before")
        marker = self.graph / "CMakeFiles/before-kind-switch"
        marker.touch()
        manifest = self.published("switched", kind="Game")
        self.assertEqual(manifest["kind"], "Game")
        self.assertFalse(marker.exists())
        self.assertTrue(self.query.is_file())
        result = self.configure(kind="Game")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse(self.query.exists())
        self.assertFalse(self.manifest.exists())


class DecisionProtocol(unittest.TestCase):
    setUp = GraphPublication.setUp
    configure = GraphPublication.configure
    published = GraphPublication.published

    def test_protocol_and_freshness(self):
        tool = Path(os.environ["PANGU_AFFECTED_TEST_TOOL"]).resolve()
        fixture_lists = self.fixture / "CMakeLists.txt"
        fixture_lists.write_text(
            fixture_lists.read_text(encoding="utf-8").replace(
                'PANGU_BUILD_TOOL_EXECUTABLE "${CMAKE_COMMAND}"',
                f'PANGU_BUILD_TOOL_EXECUTABLE "{tool.as_posix()}"',
            ).replace('add_executable(CoreTests "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp")',
                      'add_executable(CoreTests "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp" Core.cpp)'),
            encoding="utf-8",
        )
        (self.fixture / "Core.cpp").write_text("// fixture\n", encoding="utf-8")
        self.rules.write_text(json.dumps({
            "version": 1, "modules": [], "fallback": [],
            "consumers": [{"path": "Core.cpp", "areas": ["core"], "registrations": []}],
        }), encoding="utf-8")
        tool_source = self.fixture / "BuildTools/PanguBuildTool"
        analyzer = tool_source / "Private/Affected/Command.cpp"
        analyzer.parent.mkdir(parents=True)
        tool_inputs = [tool_source / "CMakeLists.txt", tool_source / "Private/Main.cpp", analyzer]
        for source in tool_inputs:
            source.write_text("# fixture tool input\n", encoding="utf-8")
        manifest = self.published("decision")
        report = self.graph / "Affected/Decision-decision.json"
        oid = "a" * 40
        snapshot = f"v1\tdetached\t{oid}\thead\t{oid}\nM\t436f72652e637070\nend\t1\n"

        def invoke(*extra, data=snapshot):
            return subprocess.run(
                [tool, "affected-tests", "--manifest", self.manifest, "--tier", "fast",
                 "--platform", manifest["platform"], "--config", "Debug", "--kind", "Editor",
                 "--mode", "Modular", *extra],
                input=data.encode("ascii"), capture_output=True, cwd=self.fixture,
            )

        def files():
            return {file: (file.stat().st_size, file.stat().st_mtime_ns)
                    for file in self.graph.rglob("*") if file.is_file()}

        before = files()
        preview = invoke("--preview")
        self.assertEqual(preview.returncode, 0, preview.stderr)
        self.assertEqual(preview.stdout.strip(), b"v1|selected|core|PanguTestsFastAreaCore",
                         preview.stderr.decode("utf-8", errors="replace"))
        self.assertEqual(files(), before)
        live_args = ("--run-id", "decision", "--report", report)
        live = invoke(*live_args)
        self.assertEqual(live.returncode, 0, live.stderr)
        self.assertEqual(preview.stdout, live.stdout)
        self.assertEqual(json.loads(report.read_bytes())["runId"], "decision")
        validated = subprocess.run([
            sys.executable, "-B", SOURCE / "Scripts/affected_decision.py", report, "decision",
            live.stdout.decode("ascii").strip(), "fast", manifest["platform"], "Debug",
            "Editor", "Modular", "detached", oid, "head", oid, "1", "--manual=",
        ], capture_output=True, check=False)
        self.assertEqual(validated.returncode, 0, validated.stderr)
        report.unlink()

        raw_branch = b"refs/heads/raw-\xff".hex()
        raw = invoke(*live_args, data=snapshot.replace("detached", raw_branch))
        self.assertEqual(raw.returncode, 0, raw.stderr)
        validator = [
            sys.executable, "-B", SOURCE / "Scripts/affected_decision.py", report, "decision",
            raw.stdout.decode("ascii").strip(), "fast", manifest["platform"], "Debug",
            "Editor", "Modular", raw_branch, oid, "head", oid, "1", "--manual=",
        ]
        checked = subprocess.run(validator, capture_output=True, check=False)
        self.assertEqual(checked.returncode, 0, checked.stderr)
        validator[-6] = b"refs/heads/raw-\xfe".hex()
        wrong_branch = subprocess.run(validator, capture_output=True, check=False)
        self.assertEqual(wrong_branch.returncode, 1, wrong_branch.stderr)
        report.unlink()

        temporary = report.with_name(report.name + ".decision.tmp")
        temporary.write_bytes(b"existing temporary decision")
        rejected = invoke(*live_args)
        self.assertNotEqual(rejected.returncode, 0)
        self.assertEqual(rejected.stdout, b"")
        self.assertFalse(report.exists())
        self.assertEqual(temporary.read_bytes(), b"existing temporary decision")
        temporary.unlink()

        config_input = self.fixture / "CMakeLists.txt"
        original_config = config_input.read_bytes()
        original_manifest = self.manifest.read_bytes()
        modified_manifest = {**manifest, "inputs": [
            row for row in manifest["inputs"] if Path(row["path"]) != config_input
        ]}
        self.assertEqual(len(modified_manifest["inputs"]), len(manifest["inputs"]) - 1)
        config_input.write_bytes(original_config + b"\n# changed configure input\n")
        self.manifest.write_text(json.dumps(modified_manifest), encoding="utf-8")
        missing_digest = invoke("--preview")
        self.assertEqual(missing_digest.returncode, 0, missing_digest.stderr)
        self.assertEqual(missing_digest.stdout.strip(), b"v1|fallback||", missing_digest.stderr)
        self.manifest.write_bytes(original_manifest)
        config_input.write_bytes(original_config)

        for source in tool_inputs:
            with self.subTest(missing_tool_input=source.name):
                saved = source.read_bytes()
                without_input = {**manifest, "inputs": [
                    row for row in manifest["inputs"] if Path(row["path"]) != source
                ]}
                self.assertEqual(len(without_input["inputs"]), len(manifest["inputs"]) - 1)
                self.manifest.write_text(json.dumps(without_input), encoding="utf-8")
                source.write_bytes(saved + b"# changed tool input\n")
                stale_tool = invoke("--preview")
                source.write_bytes(saved)
                self.assertEqual(stale_tool.returncode, 0, stale_tool.stderr)
                self.assertEqual(stale_tool.stdout.strip(), b"v1|fallback||", stale_tool.stderr)
        self.manifest.write_bytes(original_manifest)

        new_analyzer = analyzer.with_name("Extra.h")
        new_analyzer.touch()
        changed_sources = invoke("--preview")
        self.assertEqual(changed_sources.returncode, 0, changed_sources.stderr)
        self.assertEqual(changed_sources.stdout.strip(), b"v1|fallback||", changed_sources.stderr)
        new_analyzer.unlink()

        (self.fixture / "New Member.input").touch()
        stale = invoke("--preview", "--area", "core")
        self.assertEqual(stale.returncode, 0, stale.stderr)
        self.assertEqual(stale.stdout.strip(), b"v1|fallback||")
        self.assertIn("手选领域尚未验证".encode(), stale.stderr)
        self.assertEqual(invoke("--run-id", "wrong", "--report", report).returncode, 1)
        self.assertEqual(invoke("--unknown").returncode, 2)
        for bad in (snapshot.rsplit("end", 1)[0], snapshot.replace("v1", "v2"),
                    snapshot.replace("436f72652e637070", "2e2e2f78"),
                    snapshot.replace("end\t1", "M\t436f72652e637070\nend\t2")):
            failed = invoke(*live_args, data=bad)
            self.assertEqual(failed.returncode, 1, failed.stderr)
            self.assertFalse(failed.stdout)
            self.assertFalse(report.exists())

        registration = Path(manifest["registrations"])
        original_rows = registration.read_bytes()
        broken_rows = json.loads(original_rows)
        broken_rows["runId"] = "wrong"
        registration.write_text(json.dumps(broken_rows), encoding="utf-8")
        mixed = invoke(*live_args)
        self.assertEqual(mixed.returncode, 1, mixed.stderr)
        self.assertFalse(report.exists())
        registration.write_bytes(original_rows)

        model_path = Path(manifest["codemodel"])
        original_model = model_path.read_bytes()
        model = json.loads(original_model)
        target = next(row for row in model["configurations"][0]["targets"] if row["name"] == "CoreTests")
        target_path = model_path.parent / target["jsonFile"]
        original_target = target_path.read_bytes()
        target_object = json.loads(original_target)
        target_object["name"] = "bad|target"
        target["name"] = "bad|target"
        model_path.write_text(json.dumps(model), encoding="utf-8")
        bad_target_rows = json.loads(original_rows)
        core = next(row for row in bad_target_rows["registrations"] if row["name"] == "CoreTests")
        core["name"] = "bad|target"
        core["buildTargets"] = ["bad|target"]
        registration.write_text(json.dumps(bad_target_rows), encoding="utf-8")
        target_path.write_text(json.dumps(target_object), encoding="utf-8")
        invalid_target = invoke(*live_args)
        self.assertEqual(invalid_target.returncode, 1, invalid_target.stderr)
        model_path.write_bytes(original_model)
        target_path.write_bytes(original_target)
        registration.write_bytes(original_rows)
        self.assertFalse(report.exists())

        for bad_manifest in ("{", json.dumps({**manifest, "version": 2}),
                             self.manifest.read_text(encoding="utf-8").replace(
                                 '"version":1', '"version":1,"version":1', 1)):
            self.manifest.write_text(bad_manifest, encoding="utf-8")
            failed = invoke(*live_args)
            self.assertEqual(failed.returncode, 1, failed.stderr)
            self.assertFalse(report.exists())


        self.manifest.write_bytes(original_manifest)
        # 本轮普通增量配置重新读取规则及目录成员。旧发布不能在新一轮复用。
        self.rules.write_text(json.dumps({
            "version": 1, "modules": [], "consumers": [],
            "fallback": [{"path": "Core.cpp", "reason": "fixture rule changed"}],
        }), encoding="utf-8")
        changed_rules = invoke(*live_args)
        self.assertEqual(changed_rules.returncode, 1, changed_rules.stderr)
        self.assertFalse(report.exists())
        self.published("reconfigured")
        self.assertEqual(invoke(*live_args).returncode, 1)
        updated = invoke("--run-id", "reconfigured", "--report", report)
        self.assertEqual(updated.returncode, 0, updated.stderr)
        self.assertEqual(updated.stdout.strip(), b"v1|fallback||")
        self.assertIn(b"fixture rule changed", updated.stderr)

    @unittest.skipUnless(hasattr(os, "mkfifo"), "需要 POSIX FIFO 控制 File API 读取时机")
    def test_publication_replaced_during_read(self):
        self.rules.write_text('{"version":1,"modules":[],"consumers":[],"fallback":[]}', encoding="utf-8")
        manifest = self.published("first")
        tool = Path(os.environ["PANGU_AFFECTED_TEST_TOOL"]).resolve()
        report = self.graph / "Affected/Decision-first.json"
        cmake_files = Path(manifest["cmakeFiles"])
        contents = cmake_files.read_bytes()
        cmake_files.unlink()
        os.mkfifo(cmake_files)

        second_rows = Path(manifest["registrations"]).with_stem("Registrations-second")
        rows = json.loads(Path(manifest["registrations"]).read_bytes())
        second_rows.write_text(json.dumps({**rows, "runId": "second"}), encoding="utf-8")
        replacement = self.manifest.with_suffix(".replacement")
        replacement.write_text(json.dumps({
            **manifest, "runId": "second", "registrations": second_rows.as_posix(),
        }), encoding="utf-8")

        oid = "a" * 40
        snapshot = f"v1\tdetached\t{oid}\thead\t{oid}\nM\t436f72652e637070\nend\t1\n"
        args = [tool, "affected-tests", "--manifest", self.manifest, "--tier", "fast",
                "--platform", manifest["platform"], "--config", "Debug", "--kind", "Editor",
                "--mode", "Modular", "--run-id", "first", "--report", report]
        with tempfile.TemporaryFile() as request:
            request.write(snapshot.encode("ascii"))
            request.seek(0)
            with subprocess.Popen(args, stdin=request, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  cwd=self.fixture) as process:
                try:
                    deadline = time.monotonic() + 10
                    while True:
                        try:
                            writer = os.open(cmake_files, os.O_WRONLY | os.O_NONBLOCK)
                            break
                        except OSError as error:
                            if error.errno != errno.ENXIO or process.poll() is not None or time.monotonic() > deadline:
                                raise
                            time.sleep(0.01)
                    os.set_blocking(writer, True)
                    with os.fdopen(writer, "wb") as response:
                        replacement.replace(self.manifest)
                        response.write(contents)
                    stdout, stderr = process.communicate(timeout=10)
                finally:
                    if process.poll() is None:
                        process.kill()
        self.assertEqual(process.returncode, 1, stderr)
        self.assertFalse(stdout)
        self.assertFalse(report.exists())

    def test_git_add_and_move(self):
        git = GitSnapshot()
        git.setUp()
        self.addCleanup(git.doCleanups)
        tool = Path(os.environ["PANGU_AFFECTED_TEST_TOOL"]).resolve()
        fixture_lists = self.fixture / "CMakeLists.txt"
        lists = fixture_lists.read_text(encoding="utf-8")
        lists = lists.replace('PANGU_BUILD_TOOL_EXECUTABLE "${CMAKE_COMMAND}"',
                              f'PANGU_BUILD_TOOL_EXECUTABLE "{tool.as_posix()}"')
        lists = lists.replace(
            'add_executable(CoreTests "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp")',
            'file(GLOB stableSources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Stable/*.cpp")\n'
            'add_executable(CoreTests "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp" ${stableSources})',
        )
        fixture_lists.write_text(lists, encoding="utf-8")
        self.rules.write_text(json.dumps({
            "version": 1, "consumers": [], "fallback": [],
            "modules": [{"root": "Stable", "targets": ["CoreTests"], "areas": ["core"], "publicRoots": [],
                         "privateRoots": ["Stable/"], "exclusiveInputs": ["Stable/Original.cpp"]}],
        }), encoding="utf-8")
        sources = self.fixture / "Stable"
        sources.mkdir()
        (sources / "Original.cpp").write_text("// original\n", encoding="utf-8")
        git.write("Stable/Original.cpp", "// original\n")
        baseline = git.commit("stable target")
        self.published("before-add")

        def decide(run_id, expected_changes):
            manifest = self.published(run_id)
            snapshots = [git.invoke(shell, "fast", baseline) for shell in git.shells]
            for snapshot in snapshots:
                self.assertEqual(snapshot.returncode, 0, snapshot.stderr)
                header, *records, trailer = snapshot.stdout.decode("ascii").splitlines()
                self.assertIn(f"\texplicit\t{baseline}", header)
                self.assertEqual(trailer, f"end\t{len(expected_changes)}")
                self.assertEqual(
                    {bytes.fromhex(record[2:]).decode("utf-8"): record[0] for record in records},
                    expected_changes,
                )
            report = self.graph / "Affected" / f"Decision-{run_id}.json"
            common = [tool, "affected-tests", "--manifest", self.manifest, "--tier", "fast",
                      "--platform", manifest["platform"], "--config", "Debug", "--kind", "Editor",
                      "--mode", "Modular"]
            live = subprocess.run(
                [*common, "--run-id", run_id, "--report", report],
                input=snapshots[0].stdout, capture_output=True, cwd=self.fixture,
            )
            self.assertEqual(live.returncode, 0, live.stderr)
            self.assertEqual(live.stdout.strip(), b"v1|selected|core|PanguTestsFastAreaCore")
            result = json.loads(report.read_bytes())
            self.assertTrue(result["limited"])
            for path in expected_changes:
                self.assertTrue(any(reason.startswith(f"{path} -> ") and reason.endswith(" -> core")
                                    for reason in result["reasons"]), result["reasons"])
            preview = subprocess.run(
                [*common, "--preview"], input=snapshots[0].stdout, capture_output=True, cwd=self.fixture,
            )
            self.assertEqual(preview.returncode, 0, preview.stderr)
            self.assertEqual(preview.stdout, live.stdout, preview.stderr)

        git.write("Stable/Added.cpp", "// added\n")
        git.commit("add source to stable target")
        (sources / "Added.cpp").write_text("// added\n", encoding="utf-8")
        decide("after-add", {"Stable/Added.cpp": "A"})

        git.git("mv", "Stable/Original.cpp", "Stable/Moved.cpp")
        git.commit("move source inside stable target")
        (sources / "Original.cpp").rename(sources / "Moved.cpp")
        decide("after-move", {"Stable/Added.cpp": "A", "Stable/Original.cpp": "D", "Stable/Moved.cpp": "A"})


class ScriptSelection(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if os.name != "nt":
            return
        temporary = tempfile.TemporaryDirectory(
            prefix="pangu script stub-", dir=os.environ.get("PANGU_AFFECTED_TEST_ROOT"),
        )
        cls.addClassCleanup(temporary.cleanup)
        cls.analyzer = Path(temporary.name) / "PanguBuildTool.exe"
        compiler = os.environ.get("PANGU_AFFECTED_TEST_CXX") or shutil.which("clang++")
        subprocess.run([
            compiler, "-std=c++23", "-fno-exceptions",
            str(SOURCE / "Tests/Scripts/Affected/Graph/ScriptStubWindows.cpp"),
            "-o", str(cls.analyzer),
        ], check=True, capture_output=True)

    def setUp(self):
        git = GitSnapshot()
        git.setUp()
        self.addCleanup(git.doCleanups)
        self.git = git
        for path in (
            "Scripts/build.ps1", "Scripts/build.sh",
            "Scripts/affected-git.ps1", "Scripts/affected-git.sh",
            "Scripts/affected_decision.py",
            "cmake/Testing/AffectedDocs.txt",
        ):
            target = git.root / path
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(SOURCE / path, target)
        git.write(".gitignore", "ignored\n/Build/\n/.script-fixture/\n")
        git.write("Scripts/test-performance.py", "# Stub only records execution phases.\n")
        git.commit("add script fixture")
        self.tool_home = git.root / ".script-fixture/home"
        self.stubs = git.root / ".script-fixture/bin"
        self.stubs.mkdir(parents=True)
        self.calls = self.stubs / "calls.jsonl"
        self.host = "macOS" if sys.platform == "darwin" else "Linux"
        for tool in ("cmake", "ctest"):
            executable = self.stubs / tool
            executable.write_bytes(
                f'#!/bin/sh\nexec "$PANGU_STUB_PYTHON" "$PANGU_STUB_DRIVER" {tool} "$@"\n'.encode("ascii"),
            )
            executable.chmod(0o755)
            if os.name == "nt":
                (self.stubs / f"{tool}.ps1").write_text(
                    f"& $env:PANGU_STUB_PYTHON $env:PANGU_STUB_DRIVER {tool} @args\nexit $LASTEXITCODE\n",
                    encoding="ascii",
                )

    def graph(self, shell):
        if shell == "powershell":
            return self.git.root / "Build/Windows/Tests/Engine"
        return self.tool_home / f"PanguEngineBuild/{self.host}/Tests/Engine"

    def install_analyzer(self, shell):
        target = self.graph(shell) / "BuildTools/PanguBuildTool"
        target.mkdir(parents=True, exist_ok=True)
        if shell == "powershell":
            shutil.copy2(self.analyzer, target)
        else:
            executable = target / "PanguBuildTool"
            executable.write_bytes(
                b'#!/bin/sh\nexec "$PANGU_STUB_PYTHON" "$PANGU_STUB_DRIVER" analyze "$@"\n',
            )
            executable.chmod(0o755)

    def invoke(self, shell, *args, behavior="", selection=None):
        self.calls.unlink(missing_ok=True)
        env = dict(self.git.env)
        env.pop("PANGU_CTEST_SELECTION", None)
        if selection:
            env["PANGU_CTEST_SELECTION"] = selection
        env.update(
            PATH=f"{self.stubs}{os.pathsep}{env['PATH']}",
            PANGU_STUB_DRIVER=str(SOURCE / "Tests/Scripts/Affected/Graph/ScriptStub.py"),
            PANGU_STUB_PYTHON=sys.executable, PANGU_STUB_BEHAVIOR=behavior,
            PANGU_STUB_GRAPH=str(self.graph(shell)), PANGU_STUB_LOG=str(self.calls),
        )
        if shell == "powershell":
            command = [
                self.git.shells[shell], "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-File", "Scripts/build.ps1",
            ]
        elif os.name == "nt":
            # 模拟 Linux 宿主入口，沿用 Git Bash 的原生 Git。
            command = [
                self.git.shells[shell], "-c",
                'uname() { printf "Linux\\n"; }; export -f uname; '
                'export HOME="$PWD/.script-fixture/home"; exec bash Scripts/build.sh "$@"',
                "build.sh",
            ]
        else:
            env["HOME"] = str(self.tool_home)
            command = [self.git.shells[shell], "Scripts/build.sh"]
        result = subprocess.run(
            [*command, *args], cwd=self.git.root, env=env, capture_output=True, check=False,
            timeout=60,
        )
        result.calls = [json.loads(line) for line in self.calls.read_bytes().splitlines()] if self.calls.exists() else []
        return result

    def check(self, result, code, phases=()):
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        self.assertEqual([call["stage"] for call in result.calls], list(phases))

    @staticmethod
    def options(shell):
        return ("-Affected", "-Base", "-Area", "-DryRun") if shell == "powershell" else (
            "--affected", "--base", "--area", "--dry-run",
        )

    def test_clean_and_documentation_skip_without_tools(self):
        for change in (None, "wiki/guide.md"):
            if change:
                self.git.write(change, "documentation\n")
            for shell in self.git.shells:
                with self.subTest(shell=shell, change=change):
                    option = "-Affected" if shell == "powershell" else "--affected"
                    report = self.graph(shell) / "Testing/Performance/fast.json"
                    report.parent.mkdir(parents=True, exist_ok=True)
                    previous = b'{"previous":true}\n'
                    report.write_bytes(previous)
                    junit = report.with_suffix(".xml")
                    previous_junit = b"<testsuites/>\n"
                    junit.write_bytes(previous_junit)
                    result = self.invoke(shell, "fast", option)
                    self.check(result, 0)
                    self.assertIn(b"skip", result.stdout)
                    self.assertEqual(report.read_bytes(), previous)
                    self.assertEqual(junit.read_bytes(), previous_junit)

    def test_arguments_and_read_only_preview(self):
        self.git.write(GIT_CASES["modified"], "changed\n")
        for shell in self.git.shells:
            affected, base, area, dry = self.options(shell)
            for args in (
                ("full", affected), ("build", affected), ("help", affected), ("fast", base, "HEAD"),
                ("fast", affected, base), ("fast", affected, base, " "), ("fast", affected, base, "HEAD", base, "HEAD"),
                ("fast", affected, "--invalid"), ("fast", affected, area, "core,"),
                (("-ListAreas" if shell == "powershell" else "--list-areas"), affected),
            ):
                with self.subTest(shell=shell, args=args):
                    self.check(self.invoke(shell, *args), 2)
            with self.subTest(shell=shell):
                self.check(self.invoke(shell, "fast", affected, base, "missing-ref"), 1)
                result = self.invoke(shell, "fast", affected, dry, area, "core")
                self.check(result, 0)
                self.assertIn(b"fallback", result.stdout)
                self.assertFalse(self.graph(shell).exists())

    def test_selected_and_fallback_reuse_existing_execution(self):
        self.git.write(GIT_CASES["modified"], "changed\n")
        self.git.write("docs/ordinary.md", "changed\n")
        phases = ("configure", "analyze", "build", "ctest")
        for shell in self.git.shells:
            with self.subTest(shell=shell):
                affected, base, area, dry = self.options(shell)
                self.install_analyzer(shell)
                previous_report = self.graph(shell) / "Affected/previous.json"
                previous_report.parent.mkdir(parents=True)
                previous_report.write_bytes(b"existing decision")
                entire = self.invoke(shell, "fast")
                self.check(entire, 0, ("configure", "build", "ctest"))
                manual = self.invoke(shell, "fast", area, "core")
                self.check(manual, 0, ("configure", "build", "ctest"))
                result = self.invoke(shell, "fast", affected, base, "HEAD")
                self.check(result, 0, phases)
                self.assertIn("\nend\t2\n", result.calls[1]["snapshot"].replace("\r\n", "\n"))
                self.assertEqual(result.calls[2]["args"], manual.calls[1]["args"])
                self.assertEqual(result.calls[3]["cases"], manual.calls[2]["cases"])
                self.assertTrue(result.calls[3]["decision_exists"])
                self.assertEqual(list(previous_report.parent.glob("*.json")), [previous_report])
                self.assertEqual(previous_report.read_bytes(), b"existing decision")
                union = self.invoke(shell, "fast", affected, area, "extra,extra")
                self.check(union, 0, phases)
                self.assertEqual(union.calls[1]["args"][-6:-4], ["--area", "extra"])
                self.assertIn("^area[.](core|extra)$", union.calls[3]["args"])
                fallback = self.invoke(shell, "fast", affected, area, "extra", behavior="fallback",
                                       selection="fast,core")
                self.check(fallback, 0, phases)
                self.assertEqual(fallback.calls[2]["args"], entire.calls[1]["args"])
                self.assertEqual(fallback.calls[3]["cases"], entire.calls[2]["cases"])
                preview = self.invoke(shell, "fast", affected, dry)
                self.check(preview, 0, ("analyze",))
                self.assertIn(b"selected", preview.stdout)

    def test_manual_only_and_failures(self):
        for shell in self.git.shells:
            with self.subTest(shell=shell):
                affected, base, area, dry = self.options(shell)
                self.install_analyzer(shell)
                result = self.invoke(shell, "fast", affected, area, "extra")
                self.check(result, 0, ("configure", "analyze", "build", "ctest"))
                self.assertEqual(result.calls[3]["cases"], ["extra"])
                self.assertTrue(result.calls[3]["decision_exists"])
                self.check(self.invoke(shell, "fast", affected, area, "empty"), 1, ("configure", "analyze"))
        self.git.write(GIT_CASES["modified"], "changed\n")
        for shell in self.git.shells:
            affected, base, area, dry = self.options(shell)
            for behavior, expected, calls in (
                ("configure-failure", 37, ("configure",)),
                ("analyze-failure", 37, ("configure", "analyze")),
                ("polluted", 1, ("configure", "analyze")),
                ("nul-output", 1, ("configure", "analyze")),
                ("bad-report", 1, ("configure", "analyze")),
                ("missing-report", 1, ("configure", "analyze")),
                ("bad-target", 1, ("configure", "analyze")),
                ("changed-snapshot", 1, ("configure",)),
                ("build-failure", 37, ("configure", "analyze", "build")),
                ("ctest-failure", 37, ("configure", "analyze", "build", "ctest")),
            ):
                with self.subTest(shell=shell, behavior=behavior):
                    result = self.invoke(shell, "fast", affected, behavior=behavior)
                    (self.git.root / "new-during-configure.cpp").unlink(missing_ok=True)
                    self.check(result, expected, calls)
                    self.assertFalse(list((self.graph(shell) / "Affected").glob("*.json")))

    def test_real_discovery_isolation(self):
        fixture = GraphPublication()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        cmake = os.environ.get("PANGU_AFFECTED_TEST_CMAKE", "cmake")
        ctest = os.environ.get("PANGU_AFFECTED_TEST_CTEST", "ctest")

        def run(*args, selection=None):
            env = dict(fixture.env)
            env.pop("PANGU_CTEST_SELECTION", None)
            if selection:
                env["PANGU_CTEST_SELECTION"] = selection
            result = subprocess.run(args, env=env, capture_output=True, timeout=60, check=False)
            return result.returncode, result.stdout + result.stderr

        options = ("-DSCRIPT_SELECTION_FIXTURE=ON",)
        configured = fixture.configure(options=options)
        self.assertEqual(configured.returncode, 0, configured.stdout + configured.stderr)
        code, output = run(cmake, "--build", fixture.graph, "--target", "StaleTests")
        self.assertEqual(code, 0, output)
        configured = fixture.configure("discovery-proof", options=(*options, "-DFAIL_UNRELATED_BUILD=ON"))
        self.assertEqual(configured.returncode, 0, configured.stdout + configured.stderr)

        code, output = run(cmake, "--build", fixture.graph, "--target", "PanguTestsFastAreaCore")
        self.assertEqual(code, 0, output)
        self.assertNotIn(b"UNRELATED_BUILD_RAN", output)
        code, output = run(
            ctest, "--test-dir", fixture.graph, "-L", "^area[.]core$", "-V", "--no-tests=error",
            selection="fast,core",
        )
        self.assertEqual(code, 0, output)
        self.assertIn(b"Isolated.Runs", output)
        self.assertIn(b"NestedPass", output)
        self.assertNotIn(b"STALE_DISCOVERY_RAN", output)

        code, output = run(cmake, "--build", fixture.graph, "--target", "PanguTestsFast")
        self.assertNotEqual(code, 0, output)
        self.assertIn(b"UNRELATED_BUILD_RAN", output)
        code, output = run(ctest, "--test-dir", fixture.graph, "-L", "^area[.]core$", "-N", "--no-tests=error")
        self.assertNotEqual(code, 0, output)
        self.assertIn(b"STALE_DISCOVERY_RAN", output)

    def test_strict_decision_validation(self):
        self.git.write(GIT_CASES["modified"], "changed\n")
        for shell in self.git.shells:
            affected, _, area, _ = self.options(shell)
            self.install_analyzer(shell)
            for behavior in ("invalid-json", "duplicate-field", "bad-fallback-manual", "bad-request", "bad-field-type"):
                with self.subTest(shell=shell, behavior=behavior):
                    result = self.invoke(shell, "fast", affected, area, "core", behavior=behavior)
                    self.check(result, 1, ("configure", "analyze"))


if __name__ == "__main__":
    unittest.main()
