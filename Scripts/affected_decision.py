"""读取并验证 PanguBuildTool 发布的受影响测试决定。"""

import argparse
import json
from pathlib import Path
import re
import sys


_SLUG = re.compile(r"[a-z0-9][a-z0-9-]*")
_TARGET = re.compile(r"[a-zA-Z0-9_.+-]+")
_RUN_ID = re.compile(r"[a-zA-Z0-9_-]+")
_OID = re.compile(r"(?:[a-f0-9]{40}|[a-f0-9]{64})")
_FIELDS = {
    "version", "runId", "mode", "tier", "platform", "config", "kind", "linkMode",
    "branch", "branchHex", "headOid", "strategy", "baseOid", "changedCount", "automatic",
    "manual", "areas", "targets", "excluded", "reasons", "limited",
}


def _unique_fields(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"决定含重复字段 {key!r}")
        result[key] = value
    return result


def _invalid_constant(value):
    raise ValueError(f"决定含非法 JSON 值 {value}")


def read_decision(path):
    """读取一行完整的版本 1 决定，拒绝重复字段和不符合协议的值。"""
    raw = Path(path).read_bytes()
    if not raw.endswith(b"\n") or raw.count(b"\n") != 1 or b"\r" in raw:
        raise ValueError("决定应为以 LF 终止的一行 JSON")
    decision = json.loads(raw.decode("ascii"), object_pairs_hook=_unique_fields,
                          parse_constant=_invalid_constant)
    if not isinstance(decision, dict) or decision.keys() != _FIELDS:
        raise ValueError("决定的字段与版本 1 协议不符")
    if (type(decision["version"]) is not int or decision["version"] != 1
            or type(decision["changedCount"]) is not int or decision["changedCount"] < 0
            or type(decision["limited"]) is not bool):
        raise ValueError("决定的版本、变更数或传播标识无效")
    for key, accepted in (
        ("mode", ("selected", "fallback")),
        ("tier", ("fast", "precommit")),
        ("platform", ("windows", "linux", "macos")),
        ("config", ("Release", "Debug")),
        ("kind", ("Editor", "Game")),
        ("linkMode", ("Modular", "Monolithic")),
        ("strategy", ("head", "merge-base", "explicit")),
    ):
        if decision[key] not in accepted:
            raise ValueError(f"决定字段 {key} 的值无效")
    for key, pattern in (("runId", _RUN_ID), ("headOid", _OID), ("baseOid", _OID)):
        if not isinstance(decision[key], str) or not pattern.fullmatch(decision[key]):
            raise ValueError(f"决定字段 {key} 的值无效")
    branch = decision["branch"]
    if not isinstance(branch, str) or not (branch == "detached" or branch.startswith("refs/")):
        raise ValueError("决定的分支无效")
    branch_hex = decision["branchHex"]
    if not isinstance(branch_hex, str) or not (branch_hex == "detached" or re.fullmatch(r"(?:[a-f0-9]{2})+", branch_hex)):
        raise ValueError("决定的分支原始字节无效")
    for key, pattern in (
        ("automatic", _SLUG), ("manual", _SLUG), ("areas", _SLUG), ("targets", _TARGET),
        ("excluded", None), ("reasons", None),
    ):
        values = decision[key]
        if not isinstance(values, list) or any(
            not isinstance(value, str) or (pattern and not pattern.fullmatch(value)) for value in values
        ):
            raise ValueError(f"决定字段 {key} 的列表无效")
        if pattern and len(set(values)) != len(values):
            raise ValueError(f"决定字段 {key} 的列表含重复元素")
    areas, targets = decision["areas"], decision["targets"]
    if decision["mode"] == "selected":
        if not areas or len(areas) != len(targets) or set(areas) != set(decision["manual"] + decision["automatic"]):
            raise ValueError("选中的决定缺少领域、目标或来源")
    elif areas or targets:
        raise ValueError("回退决定不能包含局部范围")
    return decision


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("path")
    parser.add_argument("run_id")
    parser.add_argument("control")
    parser.add_argument("tier")
    parser.add_argument("platform")
    parser.add_argument("config")
    parser.add_argument("kind")
    parser.add_argument("link_mode")
    parser.add_argument("branch")
    parser.add_argument("head_oid")
    parser.add_argument("strategy")
    parser.add_argument("base_oid")
    parser.add_argument("changed_count", type=int)
    parser.add_argument("--manual", required=True)
    args = parser.parse_args()
    try:
        decision = read_decision(args.path)
        control = "|".join(("v1", decision["mode"], ",".join(decision["areas"]), ",".join(decision["targets"])))
        expected = {
            "runId": args.run_id, "tier": args.tier, "platform": args.platform, "config": args.config,
            "kind": args.kind, "linkMode": args.link_mode, "headOid": args.head_oid, "strategy": args.strategy,
            "baseOid": args.base_oid, "changedCount": args.changed_count, "branchHex": args.branch,
        }
        try:
            expected["branch"] = "detached" if args.branch == "detached" else bytes.fromhex(args.branch).decode("utf-8")
        except UnicodeDecodeError:
            # 非 UTF-8 引用以原始字节核对，JSON 中的 branch 字段用于展示。
            pass
        manual = set(args.manual.split(",")) if args.manual else set()
        if (control != args.control or manual != set(decision["manual"])
                or any(decision[key] != value for key, value in expected.items())):
            raise ValueError("决定的来源或范围与当前请求不符")
    except (OSError, ValueError, RecursionError) as error:
        print(f"影响决定无效：{error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
