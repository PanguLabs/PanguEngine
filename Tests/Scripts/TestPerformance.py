"""在临时测试根中验证 CTest 性能报告，不依赖现有构建产物。"""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


def report_path(root):
    return root / "Testing" / "Performance" / "fast.json"


def invoke(root, xml, seconds, areas, code, *options):
    source = root / "run.xml"
    source.write_text(xml, encoding="utf-8")
    return subprocess.run(
        [sys.executable, "-B", sys.argv[1], str(source), "windows", "fast", "Release",
         "Editor", "Modular", str(code), "1.5", "0.5", str(seconds), "--areas=" + areas, *options],
        capture_output=True,
    )


def run(root, xml, seconds, areas="asset,ecs", code=0, *options):
    result = invoke(root, xml, seconds, areas, code, *options)
    assert result.returncode == 0, result.stderr
    path = report_path(root)
    assert path.with_suffix(".xml").read_text(encoding="utf-8") == xml
    return json.loads(path.read_text(encoding="utf-8")), result.stdout


with tempfile.TemporaryDirectory(dir=sys.argv[2]) as directory:
    root = Path(directory)
    tests = "".join(
        f'<testcase name="case{i}" time="{i}" status="run"><properties>'
        '<property name="cmake_labels" value="run.fast;area.asset"/></properties></testcase>'
        for i in range(1, 13)
    )
    xml = ('<testsuite>' + tests + '<testcase name="skip" time="0"><skipped/></testcase>'
           '<testcase name="off" status="disabled" time="0"/></testsuite>')
    first, output = run(root, xml, 61)
    assert first["counts"] == dict(total=14, passed=12, failed=0, skipped=2)
    assert first["wall_seconds"]["total"] == 63 and first["areas"]["asset"]["seconds"] == 78
    assert [case["seconds"] for case in first["slowest"]] == list(range(12, 2, -1))
    assert first["delta_seconds"] is None and first["over_budget"] and b"WARNING" in output
    second, output = run(root, xml, 60, "ecs,asset")
    assert not second["over_budget"] and second["delta_seconds"]["test"] == -1
    assert run(root, xml, 60, "asset")[0]["delta_seconds"] is None
    changed = xml.replace("case1", "renamed")
    assert run(root, changed, 60, "asset")[0]["delta_seconds"] is None
    failed, _ = run(root, changed.replace("<skipped/>", "<failure/>"), 60, "asset", 8)
    assert failed["counts"]["failed"] == 1 and failed["delta_seconds"] is None
    assert "selection" not in first

    base = "b" * 40
    branch = "refs/heads/main"
    decision = dict(version=1, runId="example", mode="selected", tier="fast", platform="windows",
                    config="Release", kind="Editor", linkMode="Modular", branch=branch,
                    branchHex=branch.encode("utf-8").hex(),
                    headOid="a" * 40, strategy="head", baseOid=base, changedCount=1,
                    automatic=["core"], manual=["reader"], areas=["core", "reader"],
                    targets=["PanguTestsFastCore", "PanguTestsFastReader"], excluded=[],
                    reasons=["Core/Private/Input.cpp -> Core -> core"], limited=True)
    selection = root / "decision.json"
    selected_xml = xml.replace("area.asset", "area.core").replace(
        '<testcase name="skip" time="0"><skipped/></testcase>', "")
    selected_xml = selected_xml.replace('<testcase name="off" status="disabled" time="0"/>', "")

    def write_decision():
        selection.write_bytes((json.dumps(decision) + "\n").encode("ascii"))

    write_decision()
    result, _ = run(root, selected_xml, 60, "reader,core", 0, "--selection", str(selection))
    assert result["selection"]["mode"] == "selected"
    assert result["selection"]["baseOid"] == base
    assert result["scope"]["areas"] == ["core", "reader"]
    assert result["selection"]["reasons"]
    assert result["delta_seconds"] is None

    previous = report_path(root).read_bytes()
    for xml, scope in ((selected_xml, "core"), (selected_xml.replace("area.core", "area.asset"), "core,reader")):
        rejected = invoke(root, xml, 60, scope, 0, "--selection", str(selection))
        assert rejected.returncode != 0 and b"scope" in rejected.stderr, rejected.stderr
        assert report_path(root).read_bytes() == previous
    decision["platform"] = "linux"
    write_decision()
    rejected = invoke(root, selected_xml, 60, "core,reader", 0, "--selection", str(selection))
    assert rejected.returncode != 0 and b"scope" in rejected.stderr, rejected.stderr
    decision["platform"] = "windows"

    decision.update(mode="fallback", automatic=[], areas=[], targets=[], reasons=["global input"], limited=False)
    write_decision()
    fallback, _ = run(root, selected_xml.replace("</testcase>", "<failure/></testcase>", 1),
                      60, "", 37, "--selection", str(selection))
    assert fallback["scope"]["areas"] == [] and fallback["selection"]["mode"] == "fallback"
    assert fallback["exit_code"] == 37 and fallback["delta_seconds"] is None

    previous = report_path(root).read_bytes()
    selection.unlink()
    for malformed in (None, b"broken\n"):
        if malformed is not None:
            selection.write_bytes(malformed)
        rejected = invoke(root, selected_xml, 60, "", 0, "--selection", str(selection))
        assert rejected.returncode != 0, rejected.stdout
        assert report_path(root).read_bytes() == previous
