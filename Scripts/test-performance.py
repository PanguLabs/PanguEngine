"""汇总本次 CTest JUnit，保留各层级最近一次报告。"""

import argparse
import json
import math
import sys
import xml.etree.ElementTree as ET
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path

from affected_decision import read_decision


BUDGET_SECONDS = {"fast": 60, "precommit": 300}


def read_cases(path):
    cases = []
    for _, node in ET.iterparse(path):
        if node.tag != "testcase":
            continue
        seconds = float(node.get("time", "0"))
        if not math.isfinite(seconds) or seconds < 0:
            raise ValueError("invalid test duration")
        labels = node.find("properties/property[@name='cmake_labels']")
        names = labels.get("value", "").split(";") if labels is not None else []
        area = next((s[5:] for s in names if s.startswith("area.")), "unclassified")
        status = node.get("status", "run")
        if node.find("failure") is not None or node.find("error") is not None or status == "fail":
            status = "failed"
        elif node.find("skipped") is not None or status in ("disabled", "notrun", "skipped"):
            status = "skipped"
        else:
            status = "passed"
        cases.append(dict(name=node.attrib["name"], area=area, status=status, seconds=seconds))
        node.clear()
    if not cases:
        raise ValueError("no CTest cases in JUnit")
    return sorted(cases, key=lambda case: case["name"])


def compare(path, report):
    # 领域、配置、用例或跳过状态发生变化时，耗时不作直接对比。
    try:
        previous = json.loads(path.read_text(encoding="utf-8"))
        if previous["exit_code"] or report["exit_code"] or previous["scope"] != report["scope"]:
            return None

        def signature(data):
            return [(case["name"], case["area"], case["status"]) for case in data["cases"]]

        if signature(previous) != signature(report):
            return None
        return {key: round(value - previous["wall_seconds"][key], 3)
                for key, value in report["wall_seconds"].items()}
    except (OSError, ValueError, TypeError, KeyError, IndexError):
        return None


def summarize(args):
    scope = dict(platform=args.platform, tier=args.tier, config=args.config, kind=args.kind,
                 link_mode=args.mode, areas=sorted(set(filter(None, args.areas.split(",")))))
    selection = None
    if args.selection is not None:
        selection = read_decision(args.selection)
        for key, value in scope.items():
            selected = selection["linkMode" if key == "link_mode" else key]
            if (sorted(selected) if key == "areas" else selected) != value:
                raise ValueError(f"selection does not match the report scope: {key}")
    cases = read_cases(args.junit)
    if selection and selection["mode"] == "selected":
        if any(case["area"] not in scope["areas"] for case in cases):
            raise ValueError("JUnit includes cases outside the selection scope")
    wall = dict(zip(("configure", "build", "test"), args.elapsed))
    wall["total"] = round(sum(args.elapsed), 3)
    counts = Counter(case["status"] for case in cases)
    areas = {}
    for case in cases:
        row = areas.setdefault(case["area"], dict(count=0, passed=0, failed=0, skipped=0, seconds=0.0))
        row["count"] += 1
        row[case["status"]] += 1
        row["seconds"] += case["seconds"]
    for row in areas.values():
        row["seconds"] = round(row["seconds"], 6)
    ran = (case for case in cases if case["status"] != "skipped")
    slowest = sorted(ran, key=lambda case: -case["seconds"])[:10]
    budget = BUDGET_SECONDS.get(args.tier)
    report = dict(finished_utc=datetime.now(timezone.utc).isoformat(timespec="seconds"),
                  scope=scope, exit_code=args.exit_code, wall_seconds=wall,
                  test_budget_seconds=budget, over_budget=budget is not None and wall["test"] > budget,
                  counts=dict(total=len(cases), passed=counts["passed"], failed=counts["failed"],
                              skipped=counts["skipped"]), areas=areas, slowest=slowest, cases=cases)
    if selection is not None:
        report["selection"] = selection
    directory = args.junit.parent / "Testing" / "Performance"
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / (args.tier + ".json")
    delta = report["delta_seconds"] = compare(path, report)
    temporary = args.junit.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    temporary.replace(path)
    args.junit.replace(path.with_suffix(".xml"))

    print(f"\nTest Summary   {args.platform}-{args.tier}   {args.config} / {args.kind} / {args.mode}")
    print("{total} tests    {passed} passed    {failed} failed    {skipped} skipped".format(**report["counts"]))
    print("\nWall time" + ("                 vs previous" if delta else ""))
    for key, seconds in wall.items():
        change = f"  {delta[key]:+10.3f}s" if delta else ""
        print(f"  {key:<11} {seconds:10.3f}s{change}")
    if report["over_budget"]:
        print(f"WARNING: {args.tier} test phase exceeded {budget}s budget")
    print("\nArea                      Tests   Failed  Skipped   Sum of case times")
    for name, row in sorted(areas.items(), key=lambda item: (-item[1]["seconds"], item[0])):
        print(f"  {name:<23} {row['count']:5} {row['failed']:8} {row['skipped']:8} {row['seconds']:15.3f}s")
    if slowest:
        print("\nSlowest tests")
        for case in slowest:
            print(f"  {case['seconds']:9.3f}s  {case['name']}")
    print(f"Report: {path}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("junit", type=Path)
    parser.add_argument("platform")
    parser.add_argument("tier", choices=("fast", "precommit", "full"))
    parser.add_argument("config")
    parser.add_argument("kind")
    parser.add_argument("mode")
    parser.add_argument("exit_code", type=int)
    parser.add_argument("elapsed", nargs=3, type=float)
    parser.add_argument("--areas", default="")
    parser.add_argument("--selection", type=Path)
    try:
        summarize(parser.parse_args())
    except (OSError, ET.ParseError, ValueError, KeyError, RecursionError) as error:
        sys.exit(f"CTest performance report unavailable: {error}")
