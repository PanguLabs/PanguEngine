"""直接执行一个 GoogleTest 用例并核对本次运行的 XML。"""

import argparse
from pathlib import Path
import subprocess
import tempfile
from xml.etree import ElementTree


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("expected_name")
    parser.add_argument("work", type=Path)
    args = parser.parse_args()

    work = Path(tempfile.mkdtemp(prefix="gtest-", dir=args.work.resolve(strict=True)))
    report = work / "result.xml"
    result = subprocess.run(
        [
            args.executable.resolve(strict=True),
            f"--gtest_filter={args.expected_name}",
            f"--gtest_output=xml:{report}",
        ],
        cwd=work,
        check=False,
    )
    if result.returncode:
        raise SystemExit(f"{args.expected_name} exited with {result.returncode}; report: {report}")

    cases = ElementTree.parse(report).findall(".//testcase")
    if len(cases) == 1:
        case = cases[0]
        name = f"{case.get('classname')}.{case.get('name')}"
        if (
            name == args.expected_name
            and case.get("status") == "run"
            and case.get("result") == "completed"
            and all(case.find(tag) is None for tag in ("failure", "error", "skipped"))
        ):
            print(f"{name} passed; report: {report}")
            return
    raise SystemExit(f"Expected one completed GoogleTest case {args.expected_name}; report: {report}")


if __name__ == "__main__":
    main()
