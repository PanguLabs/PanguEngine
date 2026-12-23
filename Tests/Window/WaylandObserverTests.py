"""验证 Wayland Game 观察器对挂起、失焦和恢复证据的判定。"""

import unittest

from ObserveWaylandWindow import advancing, event_after, material_frame, verify_pause


class WaylandObserverTests(unittest.TestCase):
    def test_progress_at_ordinary_focus_loss(self):
        trace = ["window-focus-lost", "window-stepped", "window-presented"]
        lost = event_after(trace, 0, "window-focus-lost")
        self.assertEqual(advancing(trace, lost, unfocused=True), (1, 1))
        self.assertIsNone(event_after(trace, 0, "window-suspended"))
        self.assertIsNone(advancing(trace[:1], lost, unfocused=True))
        with self.assertRaisesRegex(RuntimeError, "entered native suspension"):
            advancing(trace + ["window-suspended"], lost, unfocused=True)

    def test_pause_requires_both_counters_to_stop_until_actual_resume(self):
        trace = ["window-stepped", "window-presented", "window-suspended", "window-focus-lost"]
        suspended = event_after(trace, 0, "window-suspended")
        verify_pause(trace, suspended)
        for event in ("window-stepped", "window-presented", "window-restored"):
            with self.subTest(event=event), self.assertRaisesRegex(RuntimeError, "during native suspension"):
                verify_pause(trace + [event], suspended)
        resumed = trace + ["window-restored", "window-stepped", "window-presented"]
        restored = event_after(resumed, len(trace), "window-restored")
        verify_pause(resumed, suspended, restored)
        self.assertEqual(advancing(resumed, restored), (1, 1))
        self.assertIsNone(advancing(resumed[:restored], restored))
        self.assertIsNone(event_after(resumed, restored, "window-restored"))
        with self.assertRaisesRegex(RuntimeError, "restored before"):
            verify_pause(resumed + ["window-restored"], suspended, len(resumed) + 1)

    def test_old_buffer_cannot_satisfy_restored_pixels(self):
        rect = {"x": 0, "y": 0, "width": 10, "height": 10}
        node = {"rect": rect, "window_rect": rect}
        expected = ("1e5bde", "36d28f")
        pixels = bytearray(300)
        for left, right in (("e82d1c", "ffb433"), expected):
            for x, y, color in ((3, 3, left), (5, 5, right), (6, 6, right)):
                offset = (y * 10 + x) * 3
                pixels[offset:offset + 3] = bytes.fromhex(color)
            self.assertEqual(material_frame(node, pixels, expected), (left, right) == expected)

        wrong_samples = ((3, 3, "e82d1c"), (5, 5, "ffb433"), (6, 6, "ffb433"),
                         (1, 1, "ffffff"), (8, 8, "ffffff"))
        for x, y, color in wrong_samples:
            with self.subTest(x=x, y=y, color=color):
                wrong = pixels.copy()
                offset = (y * 10 + x) * 3
                wrong[offset:offset + 3] = bytes.fromhex(color)
                self.assertFalse(material_frame(node, wrong, expected))


if __name__ == "__main__":
    unittest.main()
