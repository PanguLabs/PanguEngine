import unittest

from CheckDoorTrace import _check, check


def record(kind, **fields):
    return {"kind": kind, "session": "one", "pid": "17", "activity": "0xa", **fields}


def valid_trace():
    records = [
        record("start"),
        record("loaded", world="0xb", x=0.45),
        record("mapping", context="1", inputs="0xc", id="00000000000000000000000000003000", priority=0),
    ]

    def add(kind, **fields):
        records.append(record(kind, **fields))

    def touch(phase, contact, action):
        add("touch", phase=phase, contact=contact, action=action, device=2, generation=1, x=30, y=70)

    position = 0.0
    opening = False

    def step(number, presses, held, cancel=-1, t=None, delta=0.01):
        nonlocal position, opening
        if presses:
            opening = not opening
        position = max(0, position + (0.36 if opening else -0.36) * delta)
        x = 0.45 + position * 0.36
        if t is None:
            t = 100 + (number - 1) * 10
        add("step", step=number, presses=presses, held=held, x=x, cancel=cancel, t=t, delta=delta, world="0xb",
            active=1, inputs="0xc", context="1")

    add("command", cmd=1, edge="enter", generation=0, native="0xf", resumed=1, drawable=0, focused=1)
    add("command", cmd=1, edge="exit", generation=1, native="0xf", resumed=1, drawable=1, focused=1)
    add("clock", t=100)
    touch(0, 7, 0)
    step(1, 1, 1, t=100, delta=1e-9)
    add("present", generation=1, attachment=1)
    touch(0, 8, 5)
    touch(1, 7, 2)
    step(2, 0, 1)
    touch(2, 7, 6)
    touch(0, 9, 5)
    step(3, 0, 0)
    touch(2, 8, 6)
    touch(2, 9, 1)
    step(4, 0, 0)
    touch(0, 10, 0)
    step(5, 1, 1)
    touch(3, 10, 3)
    step(6, 0, 0, cancel=6)
    touch(0, 11, 0)
    touch(3, 11, 3)
    step(7, 0, 0)
    add("command", cmd=13, edge="enter", generation=1, native="0xf", resumed=1, drawable=1, focused=1)
    add("command", cmd=13, edge="exit", generation=1, native="0xf", resumed=0, drawable=1, focused=1)
    add("command", cmd=2, edge="enter", generation=1, native="0xf", resumed=0, drawable=1, focused=1)
    add("retired", generation=1, ok=1)
    add("command", cmd=2, edge="exit", generation=1, native="0xf", resumed=0, drawable=0, focused=1)
    add("command", cmd=1, edge="enter", generation=1, native="0xf", resumed=0, drawable=0, focused=1)
    add("command", cmd=1, edge="exit", generation=2, native="0xf", resumed=0, drawable=1, focused=1)
    add("command", cmd=11, edge="enter", generation=2, native="0xf", resumed=0, drawable=1, focused=1)
    add("command", cmd=11, edge="exit", generation=2, native="0xf", resumed=1, drawable=1, focused=1)
    add("clock", t=10_000)
    step(8, 0, 0, t=10_000, delta=1e-9)
    add("present", generation=2, attachment=2)
    add("touch", phase=0, contact=7, action=0, device=2, generation=2, x=30, y=70)
    step(9, 1, 1, t=10_100)
    return records


class DoorTraceTests(unittest.TestCase):
    def setUp(self):
        self.trace = valid_trace()

    def change(self, error, kind, predicate=lambda _: True, **fields):
        next(row for row in self.trace if row["kind"] == kind and predicate(row)).update(fields)
        with self.assertRaisesRegex(ValueError, error):
            check(self.trace)

    def test_same_address_new_generation(self):
        self.assertEqual(check(self.trace), [
            (row["step"], row["delta"], row["presses"], bool(row["held"]), row["x"])
            for row in self.trace if row["kind"] == "step"
        ])

    def test_restart_cannot_prove_resume(self):
        self.change("session", "step", lambda row: row["step"] == 8, session="two")

    def test_activity_cannot_change(self):
        self.change("activity", "step", lambda row: row["step"] == 8, activity="0xd")

    def test_pid_cannot_change(self):
        self.change("pid", "step", lambda row: row["step"] == 8, pid="18")

    def test_world_cannot_change(self):
        self.change("world", "step", lambda row: row["step"] == 8, world="0xd")

    def test_context_cannot_change(self):
        self.trace.insert(3, {**self.trace[2], "context": "2"})
        with self.assertRaisesRegex(ValueError, "context"):
            check(self.trace)

    def test_old_generation_cannot_present(self):
        self.change("generation", "present", lambda row: row["generation"] == 2, generation=1)

    def test_term_requires_synchronous_retirement(self):
        self.trace = [row for row in self.trace if row["kind"] != "retired"]
        with self.assertRaisesRegex(ValueError, "retir"):
            check(self.trace)

    def test_background_step(self):
        index = next(i for i, row in enumerate(self.trace) if row["kind"] == "retired")
        self.trace.insert(index, next(row for row in self.trace if row.get("step") == 8))
        with self.assertRaisesRegex(ValueError, "paused"):
            check(self.trace)

    def test_no_catch_up(self):
        self.change("delta", "step", lambda row: row["step"] == 8, delta=3)

    def test_canceled_press_cannot_toggle(self):
        self.change("press", "step", lambda row: row["step"] == 7, presses=1)

    def test_second_finger_cannot_toggle(self):
        self.change("press", "step", lambda row: row["step"] == 2, presses=1)

    def test_missing_step(self):
        self.trace = [row for row in self.trace if row.get("step") != 4]
        with self.assertRaisesRegex(ValueError, "step"):
            check(self.trace)

    def test_missing_multitouch(self):
        self.trace = [row for row in self.trace if row.get("contact") not in (8, 9)]
        next(row for row in self.trace if row.get("action") == 6)["action"] = 1
        with self.assertRaisesRegex(ValueError, "multitouch"):
            check(self.trace)

    def test_motion_during_earlier_pause_does_not_prove_motion_at_term(self):
        index = next(i for i, row in enumerate(self.trace) if row.get("cmd") == 2)
        last_step = self.trace[index - 3]
        earlier_resume = [
            record("command", cmd=11, edge="enter", generation=1, native="0xf", resumed=0, drawable=1, focused=1),
            record("command", cmd=11, edge="exit", generation=1, native="0xf", resumed=1, drawable=1, focused=1),
            record("clock", t=1000),
            dict(last_step, step=8, t=1000, delta=1e-9, x=last_step["x"] - 0.36 * 0.36 * 1e-9),
            dict(last_step, step=9, t=100_001_000, delta=0.1, x=0.45),
            record("command", cmd=13, edge="enter", generation=1, native="0xf", resumed=1, drawable=1, focused=1),
            record("command", cmd=13, edge="exit", generation=1, native="0xf", resumed=0, drawable=1, focused=1),
        ]
        self.trace[index:index] = earlier_resume
        for row in self.trace[index + len(earlier_resume):]:
            if row["kind"] == "clock":
                row["t"] += 100_000_000
            if row["kind"] == "step":
                row.update(step=row["step"] + 2, t=row["t"] + 100_000_000,
                           x=0.45 + 0.36 * 0.36 * row["delta"] * row["presses"])
        with self.assertRaisesRegex(ValueError, "retirement during motion"):
            check(self.trace)

    def test_last_cancel_requires_a_later_delivered_fresh_press(self):
        last = self.trace[-1]
        self.trace.extend([
            record("touch", phase=3, contact=7, action=3, device=2, generation=2, x=30, y=70),
            dict(last, step=10, t=10_200, presses=0, held=0, cancel=6, x=last["x"] + 0.36 * 0.36 * last["delta"]),
            record("touch", phase=0, contact=8, action=0, device=2, generation=2, x=30, y=70),
        ])
        with self.assertRaisesRegex(ValueError, "fresh press.*ACTION_CANCEL"):
            check(self.trace)

    def test_secondary_only_cancel_does_not_prove_group_cancel(self):
        cancel = next(index for index, row in enumerate(self.trace)
                      if row["kind"] == "touch" and row["contact"] == 10 and row["phase"] == 3)
        fields = dict(device=2, generation=1, x=30, y=70)
        self.trace[cancel:cancel + 1] = [
            record("touch", phase=0, contact=12, action=5, **fields),
            record("touch", phase=2, contact=10, action=6, **fields),
            record("touch", phase=3, contact=12, action=3, **fields),
        ]
        self.trace[:] = [row for row in self.trace if row.get("contact") != 11]
        next(row for row in self.trace if row.get("step") == 6)["cancel"] = -1
        with self.assertRaisesRegex(ValueError, "missing routed native ACTION_CANCEL"):
            check(self.trace)
        self.assertEqual(len(_check(self.trace, require_coverage=False)), 9)

    def test_flagged_up_cancels_primary_without_proving_group_cancel(self):
        for row in self.trace:
            if row.get("phase") == 3:
                row.update(action=1, flags=0x20)
        self.assertEqual(len(_check(self.trace, require_coverage=False)), 9)
        with self.assertRaisesRegex(ValueError, "missing routed native ACTION_CANCEL"):
            check(self.trace)

    def test_flagged_pointer_up_cancels_only_that_contact(self):
        next(row for row in self.trace if row.get("contact") == 8 and row.get("phase") == 2).update(
            phase=3, flags=0x20
        )
        self.assertEqual(len(_check(self.trace, require_coverage=False)), 9)

    def test_up_requires_cancel_flag_for_cancel_phase(self):
        self.change("native touch action disagrees with phase", "touch", lambda row: row["phase"] == 3, action=1)

    def test_flagged_up_requires_cancel_phase(self):
        self.change("native touch action disagrees with phase", "touch",
                    lambda row: row["phase"] == 2 and row["action"] == 1, flags=0x20)

    def test_partial_replay_requires_explicit_partial_path(self):
        prefix = self.trace[:8]
        with self.assertRaisesRegex(ValueError, "multitouch"):
            check(prefix)
        self.assertEqual(len(_check(prefix, require_coverage=False)), 1)

    def test_partial_replay_still_checks_steps(self):
        prefix = self.trace[:8]
        prefix[-1]["presses"] = 0
        with self.assertRaisesRegex(ValueError, "press"):
            _check(prefix, require_coverage=False)

    def test_empty(self):
        with self.assertRaisesRegex(ValueError, "empty"):
            check([])


if __name__ == "__main__":
    unittest.main()
