"""核对两个游戏消费图共用的 Engine 编译、归档和链接动作。"""

import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Fixtures"))
from NinjaActions import engine_actions


def engine_root(consumer):
    cache = consumer / "CMakeCache.txt"
    for line in cache.read_text(encoding="utf-8").splitlines():
        key, separator, value = line.partition("=")
        if separator and key.partition(":")[0] == "PANGU_ENGINE_BUILD_ROOT":
            root = Path(value)
            assert root.is_absolute(), f"Expected an absolute Engine producer root: {cache}: {root}"
            return root.resolve(strict=True)
    raise AssertionError(f"Missing PANGU_ENGINE_BUILD_ROOT in consumer cache: {cache}")


def read_actions(log):
    try:
        return engine_actions(log)
    except AssertionError as error:
        raise AssertionError("No Engine compile, archive or link actions") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first_consumer", type=Path)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("second_consumer", type=Path, nargs="?")
    parser.add_argument("--expect-new", nargs="+", default=[])
    args = parser.parse_args()
    first_root = engine_root(args.first_consumer)
    if args.second_consumer is None:
        log = (first_root / ".ninja_log").read_bytes()
        actions = read_actions(log)
        args.baseline.write_bytes(log)
        counts = ", ".join(
            f"{suffix.decode()}={sum(name.lower().endswith(suffix) for name in actions)}"
            for suffix in (b".obj", b".lib", b".dll", b".exe")
        )
        print(f"Engine producer root {first_root}; baseline actions {counts}")
        return

    second_root = engine_root(args.second_consumer)
    assert first_root.samefile(second_root), f"Different Engine producer roots: {first_root} vs {second_root}"
    before = read_actions(args.baseline.read_bytes())
    after = read_actions((second_root / ".ninja_log").read_bytes())
    changed = sorted(output for output, record in before.items() if after.get(output) != record)
    assert not changed, f"Existing Engine outputs rebuilt or disappeared from the log: {changed}"
    added = after.keys() - before.keys()
    added_names = {Path(output.decode("utf-8")).name.casefold() for output in added}
    missing = {name.casefold() for name in args.expect_new} - added_names
    assert not missing, f"Missing newly requested Engine outputs: {sorted(missing)}"
    print(f"Engine producer root {second_root}; existing outputs {len(before)}, new outputs {len(added)}, repeated actions 0")


if __name__ == "__main__":
    main()
