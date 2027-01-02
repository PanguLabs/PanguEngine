"""Record the native build entry's argv and model outcomes without a full engine build."""

import json
import os
from pathlib import Path
import sys


def main():
    stage, *args = sys.argv[1:]
    if stage == "cmake":
        stage = "build" if args[0] == "--build" else "configure"
    selection = os.environ.get("PANGU_CTEST_SELECTION")
    row = {"stage": stage, "args": args, "selection": selection}
    if stage == "analyze":
        row["snapshot"] = sys.stdin.buffer.read().decode("ascii")
    if stage == "ctest":
        row["cases"] = selection.split(",")[1:] if selection else ["core", "extra"]
        row["decision_exists"] = any(
            item.name not in ("Manifest.json", "previous.json")
            for item in (Path(os.environ["PANGU_STUB_GRAPH"]) / "Affected").glob("*.json")
        )
    with Path(os.environ["PANGU_STUB_LOG"]).open("a", encoding="utf-8") as log:
        log.write(json.dumps(row) + "\n")

    behavior = os.environ["PANGU_STUB_BEHAVIOR"]
    if behavior == stage + "-failure":
        return 37
    if stage == "configure":
        graph = Path(args[args.index("-B") + 1])
        graph.mkdir(parents=True, exist_ok=True)
        (graph / "PanguTestPython.txt").write_bytes((Path(sys.executable).as_posix() + "\n").encode("utf-8"))
        (graph / "PanguTestAreas.txt").write_text(
            "core fast PanguTestsFastAreaCore\nextra fast PanguTestsFastAreaExtra\n"
            "core precommit PanguTestsPrecommitAreaCore\nextra precommit PanguTestsPrecommitAreaExtra\n",
            encoding="ascii",
        )
        if behavior == "changed-snapshot":
            Path("new-during-configure.cpp").touch()
    if stage == "analyze":
        tier = args[args.index("--tier") + 1]
        manual = sorted(set(args[args.index("--area") + 1].split(","))) if "--area" in args else []
        mode = "fallback" if behavior in ("fallback", "bad-fallback-manual") else "selected"
        automatic = {"core"} if "\nM\t" in row["snapshot"] else set()
        areas = sorted(automatic.union(manual)) if mode == "selected" else []
        if "empty" in manual:
            return 1
        targets = [f"PanguTests{tier.title()}Area{area.title()}" for area in areas]
        if behavior == "bad-target":
            targets = ["UnrelatedTarget"]
        if "--report" in args and behavior != "missing-report":
            run_id = args[args.index("--run-id") + 1]
            report = Path(args[args.index("--report") + 1])
            report.parent.mkdir(parents=True, exist_ok=True)
            header, *_, trailer = row["snapshot"].splitlines()
            _, branch, head, strategy, base = header.split("\t")
            decision = json.dumps({
                "version": 1, "runId": "different" if behavior == "bad-report" else run_id,
                "mode": mode, "areas": areas, "targets": targets,
                "tier": tier, "platform": args[args.index("--platform") + 1],
                "config": args[args.index("--config") + 1], "kind": args[args.index("--kind") + 1],
                "linkMode": args[args.index("--mode") + 1],
                "branch": "detached" if branch == "detached" else bytes.fromhex(branch).decode("utf-8"),
                "branchHex": branch,
                "headOid": head, "strategy": strategy, "baseOid": base, "changedCount": int(trailer.split("\t")[1]),
                "automatic": sorted(automatic), "excluded": [], "reasons": [], "limited": False,
                "manual": [] if behavior == "bad-fallback-manual" else manual,
            }, separators=(",", ":"))
            if behavior == "invalid-json":
                decision = decision.rsplit(",", 1)[0] + ",garbage}"
            if behavior == "duplicate-field":
                decision = decision[:-1] + f',"mode":"{mode}"' + "}"
            if behavior == "bad-request":
                decision = decision.replace(f'"tier":"{tier}"', '"tier":"precommit"')
            if behavior == "bad-field-type":
                decision = decision.replace('"limited":false', '"limited":0')
            report.write_bytes((decision + "\n").encode("ascii"))
        prefix = "v\0" if behavior == "nul-output" else "v"
        print(f"{prefix}1|{mode}|{','.join(areas)}|{','.join(targets)}")
        if behavior == "polluted":
            print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
