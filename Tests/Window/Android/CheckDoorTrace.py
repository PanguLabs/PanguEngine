"""Verify one real OriginGame observation session and export the DoorParity TSV."""

import argparse
import math
from pathlib import Path
import re
import sys


INIT, TERM = 1, 2
START, MOVE, END, CANCEL = range(4)
DOWN, UP, MOTION_MOVE, ACTION_CANCEL, _, POINTER_DOWN, POINTER_UP = range(7)
# Android MotionEvent.FLAG_CANCELED，用于单个触点的抬起事件。
FLAG_CANCELED = 0x20
FOCUS_LOST, SESSION_SUSPENDED, SYSTEM_CANCEL = 0, 5, 6
CLOSED_X, TRAVEL, SPEED, X_SCALE = 0.45, 0.42, 0.36, 0.36
MAPPING = "00000000000000000000000000003000"


def require(condition, message):
    if not condition:
        raise ValueError(message)


class TouchGroup:
    """Keep the first contact as the only eligible primary until the group ends."""

    def __init__(self):
        self.contacts = set()
        self.primary = None
        self.pending = False
        self.presses = 0
        self.cancel = -1
        self.multitouch_stage = 0
        self.multitouch = False
        self.system_cancel = False
        self.fresh_press_pending = False
        self.delivered_after_cancel = False
        self.drag = False

    def record(self, row):
        key = (int(row["device"]), int(row["contact"]))
        phase, action = int(row["phase"]), int(row["action"])
        flags = int(row.get("flags", 0))
        is_up = action in (UP, POINTER_UP)
        if is_up:
            agrees = phase == (CANCEL if flags & FLAG_CANCELED else END)
        else:
            agrees = (action, phase) in ((DOWN, START), (POINTER_DOWN, START), (MOTION_MOVE, MOVE),
                                         (ACTION_CANCEL, CANCEL))
        require(all(math.isfinite(float(row[axis])) for axis in ("x", "y")), "invalid touch coordinates")
        require(agrees, "native touch action disagrees with phase")
        if phase == START:
            require(key not in self.contacts, "duplicate contact")
            if not self.contacts:
                require(action == DOWN, "group must start with native DOWN")
                self.primary = key
                self.pending = True
                self.presses += 1
                self.fresh_press_pending = self.system_cancel
                self.multitouch_stage = 0
            else:
                require(action == POINTER_DOWN, "additional contact must use native POINTER_DOWN")
                if self.primary is not None:
                    self.multitouch_stage = 1
                elif self.multitouch_stage == 2:
                    self.multitouch_stage = 3
            self.contacts.add(key)
            return
        require(key in self.contacts, "stale contact")
        if phase == MOVE:
            self.drag |= self.primary == key and not self.pending
            return

        self.contacts.remove(key)
        if is_up:
            require(action == (POINTER_UP if self.contacts else UP), "native up disagrees with contact group")
        if self.primary == key:
            self.primary = None
            if phase == CANCEL:
                self.fresh_press_pending = False
                if self.pending:
                    self.presses -= 1
                elif self.cancel == -1:
                    self.cancel = SYSTEM_CANCEL
                if action == ACTION_CANCEL:
                    self.system_cancel = True
                    self.delivered_after_cancel = False
            if phase == END and self.contacts and self.multitouch_stage == 1:
                self.multitouch_stage = 2
            self.pending = False
        if phase == CANCEL:
            self.multitouch_stage = 0
        if not self.contacts and self.multitouch_stage == 3:
            self.multitouch = True

    def interrupt(self, sampled_held, reason):
        self.contacts.clear()
        self.primary = None
        self.pending = False
        self.presses = 0
        self.fresh_press_pending = False
        self.multitouch_stage = 0
        if sampled_held and self.cancel == -1:
            self.cancel = reason

    def consume(self):
        result = (self.presses, self.primary is not None, self.cancel)
        self.delivered_after_cancel |= self.fresh_press_pending
        self.fresh_press_pending = False
        self.presses, self.pending, self.cancel = 0, False, -1
        return result


def check(records: list[dict]) -> list[tuple[int, float, int, bool, float]]:
    return _check(records, require_coverage=True)


def _check(records, *, require_coverage):
    require(records, "empty trace")
    reference = records[0]
    touch = TouchGroup()
    mapping = world = clock = command = None
    rows = []
    presentations = {}
    retired = set()
    active = focused = stopping = False
    generation = 0
    started = False
    needs_clock = True
    opened = False
    position = 0.0
    retired_during_motion = set()
    generations_with_press = set()
    last_time = 0

    for index, row in enumerate(records, 1):
        try:
            for identity in ("session", "pid", "activity"):
                require(row[identity] == reference[identity], f"{identity} changed")
            kind = row["kind"]
            if kind == "start":
                require(index == 1, "duplicate session start")
                started = True
            elif kind == "loaded":
                require(world is None, "world loaded twice")
                world = row["world"]
                require(float(row["x"]) == CLOSED_X, "initial door X must be 0.45")
            elif kind == "mapping":
                require(mapping is None, "context or mapping registered twice")
                require(row["id"] == MAPPING and int(row["priority"]) == 0, "incorrect active mapping")
                mapping = (row["inputs"], row["context"])
                require(int(row["context"]) > 0 and row["inputs"] != "0x0", "invalid context identity")
            elif kind == "command":
                cmd, edge = int(row["cmd"]), row["edge"]
                reported = int(row["generation"])
                if edge == "enter":
                    require(command is None, "nested callback")
                    command = cmd
                    require(reported == generation, "callback generation changed before entry")
                else:
                    require(edge == "exit" and command == cmd, "unpaired callback")
                    if cmd == INIT and int(row["drawable"]) and not active:
                        require(reported == generation + 1 or reported == generation, "native generation gap")
                    if reported != generation:
                        require(cmd == INIT and reported == generation + 1, "unexpected native generation")
                        require(not generation or generation in retired, "previous generation not retired")
                        generation = reported
                    if cmd == TERM and generation:
                        require(generation in retired and not int(row["drawable"]), "TERM returned before retirement")
                    new_active = bool(int(row["resumed"]) and int(row["drawable"]))
                    new_focus = new_active and bool(int(row["focused"]))
                    if (active and not new_active) or (focused and not new_focus):
                        touch.interrupt(bool(rows and rows[-1][3]), SESSION_SUSPENDED if not new_active else FOCUS_LOST)
                    if active and not new_active:
                        clock = None
                    needs_clock |= new_active and not active
                    active, focused, command = new_active, new_focus, None
            elif kind == "retired":
                require(command in (TERM, 15) and int(row["generation"]) == generation and int(row["ok"]) == 1,
                        "retirement must succeed inside TERM or DESTROY")
                require(generation not in retired, "duplicate retirement")
                retired.add(generation)
                if command == TERM and 0 < position < TRAVEL:
                    retired_during_motion.add(generation)
            elif kind == "clock":
                require(active and command is None, "clock reset while paused")
                clock = int(row["t"])
                needs_clock = False
            elif kind == "present":
                require(active and command is None, "present while paused")
                require(int(row["generation"]) == generation and generation not in retired, "stale present generation")
                attachment = int(row["attachment"])
                require(attachment > 0 and attachment >= presentations.get(generation, 0), "stale attachment")
                require(generation == 1 or attachment > presentations.get(generation - 1, 0),
                        "native generation reused its old attachment")
                presentations[generation] = attachment
            elif kind == "touch":
                require(focused and command is None and int(row["generation"]) == generation, "touch outside active generation")
                touch.record(row)
            elif kind == "native-cancel":
                require(int(row["generation"]) == generation, "cancel on stale native generation")
            elif kind == "step":
                require(active and command is None and generation not in retired and not stopping, "step while paused")
                require(world is not None and row["world"] == world, "world changed")
                require(mapping == (row["inputs"], row["context"]) and int(row["active"]) == 1,
                        "context identity or active mapping changed")
                step, t = int(row["step"]), int(row["t"])
                require(step == len(rows) + 1, f"step gap, expected {len(rows) + 1}")
                delta, x = float(row["delta"]), float(row["x"])
                require(math.isfinite(delta) and delta > 0 and t > last_time, "invalid step time or delta")
                last_time = t
                if clock is not None:
                    require(t >= clock and math.isclose(delta, max(t - clock, 1) / 1e9, rel_tol=1e-9, abs_tol=1e-12),
                            "first step delta includes time before clock reset")
                    clock = None
                else:
                    require(not needs_clock, "missing clock reset")
                presses, held, canceled = touch.consume()
                require(int(row["presses"]) == presses, f"press count expected {presses}")
                require(int(row["held"]) == int(held), f"held expected {int(held)}")
                require(int(row["cancel"]) == canceled, f"cancel reason expected {canceled}")
                if presses % 2:
                    opened = not opened
                position = min(TRAVEL, max(0.0, position + (1 if opened else -1) * SPEED * delta))
                require(math.isclose(x, CLOSED_X + X_SCALE * position, abs_tol=1e-10, rel_tol=0),
                        "door progress differs from the native input and delta")
                if presses:
                    generations_with_press.add(generation)
                rows.append((step, delta, presses, held, x))
            elif kind == "stopping":
                require(not stopping, "duplicate world stop")
                stopping = True
            else:
                raise ValueError(f"unexpected record {kind}")
        except (KeyError, TypeError, ValueError) as error:
            raise ValueError(f"record {index}, step {len(rows) + 1}: {error}") from error

    require(started, "missing session start")
    require(rows and world and mapping, "missing steps, world or context")
    require(command is None, "incomplete callback")
    if require_coverage:
        require(touch.multitouch, "missing native multitouch: second down, primary up, third down, all up")
        require(touch.drag, "missing move after a delivered primary press")
        require(touch.system_cancel, "missing routed native ACTION_CANCEL")
        require(touch.delivered_after_cancel, "missing delivered fresh press after routed native ACTION_CANCEL")
        require(1 in retired and 1 in presentations and 2 in presentations, "missing two presented window generations")
        motion_rebuilds = {g + 1 for g in retired_during_motion if g in presentations and g + 1 in presentations}
        require(motion_rebuilds, "missing retirement during motion between presented generations")
        require(motion_rebuilds & generations_with_press, "missing fresh press after rebuild")
    return rows


def read_log(path):
    with path.open(encoding="utf-8-sig") as stream:
        for line in stream:
            if match := re.search(r"\bPanguDoor\s*:\s*session=", line):
                fields = line[match.end() - len("session="):].strip().split()
                yield dict([field.split("=", 1) for field in fields[:3] + fields[4:]], kind=fields[3])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--partial", action="store_true",
                        help="export checked rows for partial replay; require an output ending in partial-door.tsv")
    args = parser.parse_args()
    if args.partial and not args.out.name.endswith("partial-door.tsv"):
        parser.error("partial output must end in partial-door.tsv")
    try:
        rows = _check(list(read_log(args.log)), require_coverage=not args.partial)
        with args.out.open("w", encoding="ascii", newline="\n") as stream:
            for step, delta, presses, held, x in rows:
                stream.write(f"{step}\t{delta:.17g}\t{presses}\t{int(held)}\t{x:.17g}\n")
        scope = "partial coverage" if args.partial else "full coverage"
        print(f"Verified {len(rows)} simulation steps ({scope}) in {args.log}")
    except (IndexError, OSError, ValueError) as error:
        print(f"{args.log}: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
