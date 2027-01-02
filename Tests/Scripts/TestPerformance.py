"""在临时测试根中验证 CTest 性能报告，不依赖现有构建产物。"""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


def run(root, xml, seconds, areas="asset,ecs", code=0):
    source = root / "run.xml"
    source.write_text(xml, encoding="utf-8")
    result = subprocess.run(
        [sys.executable, "-B", sys.argv[1], str(source), "windows", "fast", "Release",
         "Editor", "Modular", str(code), "1.5", "0.5", str(seconds), "--areas=" + areas],
        check=True, stdout=subprocess.PIPE,
    )
    path = root / "Testing" / "Performance" / "fast.json"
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
