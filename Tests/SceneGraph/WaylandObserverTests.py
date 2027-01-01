"""独立测试窗口身份、截图和输入的拒绝路径。"""

from contextlib import nullcontext
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Renderer" / "Acceptance"))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Window"))
import ObserveWayland as wayland
from ObserveWaylandEditor import DoorPose, compare_door_motion, cursor_visible_at, door_at, measure_door, wait_for_save_failure
from ObserveWaylandWindow import material_frame
from WaylandCandidates import candidate_visible
from WaylandVirtualSeat import private_device, verified_rectangle, virtual_keyboard


def view(pid=23, focused=True, container=42):
    return {"pid": pid, "focused": focused, "visible": True, "id": container, "app_id": "PanguEditor",
            "rect": {"x": 0, "y": 0, "width": 1, "height": 1}}


class CandidateWindow(unittest.TestCase):
    def test_requires_a_text_panel_at_the_current_caret(self):
        width = 480
        pixels = bytearray(width * 96 * 3)
        caret = (12, 10, 1, 14)
        # 预编辑高亮、空白面板、旧位置的候选窗都不能代替当前候选窗。
        def paint(x, y, w, h, value):
            for row in range(y, y + h):
                start = (row * width + x) * 3
                pixels[start:start + w * 3] = bytes([value]) * (w * 3)

        paint(12, 10, 180, 14, 180)
        self.assertFalse(candidate_visible(pixels, width, caret))
        paint(12, 24, 260, 34, 240)
        self.assertFalse(candidate_visible(pixels, width, caret))
        for x in range(75, 250, 9):
            paint(x, 34, 3, 10, 20)
        self.assertTrue(candidate_visible(pixels, width, caret))
        self.assertFalse(candidate_visible(pixels, width, (34, 10, 1, 14)))
        self.assertFalse(candidate_visible(pixels, width, (12, 24, 1, 14)))


class AssetWindows(unittest.TestCase):
    def test_keeps_nested_keyboard(self):
        import ObserveEditorAssets as assets
        with (tempfile.TemporaryDirectory() as directory,
              patch.dict(os.environ, XDG_RUNTIME_DIR=directory),
              patch.object(assets.sys, "platform", "linux"),
              patch.object(assets, "Run"),
              patch.object(assets, "nested_sway", return_value=nullcontext({})) as nested):
            assets.observe(Path(directory), None, None, None, None, None)
            self.assertTrue(nested.call_args.kwargs.get("input_tools"))

    def test_captures_ppm_with_binary_line_breaks(self):
        from ObserveWaylandEditor import capture_asset
        from EditorAssetEvidence import image_pixels

        observer = Mock()
        rgb = b"\x0a\x23\xff" * 9
        ppm = b"P6\n3 3\n255\n" + rgb
        observer.photograph.return_value = (view(), ppm, rgb)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.assertEqual(capture_asset(observer, root, "test"), (23, 42))
            width, height, sample = image_pixels(root / "test.ppm")
            self.assertEqual((width, height, sample(1, 1)), (3, 3, rgb[:3]))


class Ownership(unittest.TestCase):
    def setUp(self):
        self.owned = Mock(pid=23, args=["editor"], returncode=1)
        self.owned.poll.return_value = None
        self.foreign = Mock(pid=24)
        self.tree = Mock(return_value=[view()])
        self.run = Mock(return_value=b"P6\n1 1\n255\n\xff\x00\x00")

    def observer(self):
        return wayland.Foreground(self.owned, "PanguEditor", self.tree, self.run)

    def rejected(self, reason):
        with self.assertRaisesRegex(RuntimeError, reason):
            self.observer().key("-k", "e")
        self.run.assert_not_called()
        self.foreign.terminate.assert_not_called()

    def test_wrong_pid(self):
        self.tree.return_value = [view(pid=self.foreign.pid)]
        self.rejected("foreground")

    def test_focus_lost(self):
        self.tree.return_value = [view(focused=False), view(pid=self.foreign.pid, container=43)]
        self.rejected("foreground")

    def test_process_exit(self):
        self.owned.poll.return_value = 1
        self.rejected("exited early")

    def test_same_color_decoy(self):
        self.tree.side_effect = [[view()], [view(pid=self.foreign.pid, container=43)]]
        with self.assertRaisesRegex(RuntimeError, "foreground"):
            self.observer().key("-k", "e")
        self.run.assert_called_once()
        self.assertEqual(self.run.call_args.args[0][0], "grim")

    def test_empty_screenshot(self):
        self.run.return_value = b""
        with self.assertRaisesRegex(RuntimeError, "screenshot"):
            self.observer().key("-k", "e")
        self.run.assert_called_once()

    def test_timeout(self):
        self.run.side_effect = subprocess.TimeoutExpired("grim", 5)
        with self.assertRaises(subprocess.TimeoutExpired):
            self.observer().key("-k", "e")
        self.run.assert_called_once()

    def test_verified_input(self):
        self.observer().key("-k", "e")
        self.assertEqual(self.run.call_args.args[0], ["wtype", "-k", "e", "-s", "100"])

    def test_focus_lost_after_screenshot_stops_dispatch(self):
        self.tree.side_effect = [[view()], [view()], [view(focused=False), view(pid=self.foreign.pid)]]
        with self.assertRaisesRegex(RuntimeError, "foreground"):
            self.observer().key("-k", "e")
        self.run.assert_called_once()
        self.assertEqual(self.run.call_args.args[0][0], "grim")

    def test_virtual_input_rejects_wrong_owner(self):
        self.tree.return_value = [view(pid=self.foreign.pid)]
        with self.assertRaisesRegex(RuntimeError, "foreground"):
            verified_rectangle(self.observer())
        self.run.assert_not_called()

    def test_virtual_input_rejects_focus_loss_after_screenshot(self):
        self.tree.side_effect = [[view()], [view()], [view(focused=False), view(pid=self.foreign.pid)]]
        with self.assertRaisesRegex(RuntimeError, "foreground"):
            verified_rectangle(self.observer())
        self.run.assert_called_once()
        self.assertEqual(self.run.call_args.args[0][0], "grim")

    def test_virtual_keyboard_stops_sending_text_after_first_key_loses_focus(self):
        client = Mock()
        with patch("WaylandVirtualSeat.private_device", return_value=nullcontext(client)):
            with virtual_keyboard({}, "123") as send:
                client.reset_mock()
                client.sync.side_effect = lambda: setattr(
                    self.tree, "return_value", [view(focused=False), view(pid=self.foreign.pid, container=43)])
                with self.assertRaisesRegex(RuntimeError, "foreground"):
                    send(self.observer(), text="123")
        messages = [(call.args[:2], struct.unpack("=III", call.args[2])[1:]) for call in client.send.call_args_list]
        self.assertEqual(messages, [((6, 1), (2, 1)), ((6, 1), (2, 0))])
        client.sync.assert_called_once_with()

    def test_virtual_input_rejects_parent_session_socket(self):
        tools = {"XDG_RUNTIME_DIR": "/run/user/1000", "WAYLAND_DISPLAY": "wayland-0",
                 "SWAYSOCK": "/run/user/1000/sway-ipc.1000.1.sock"}
        with self.assertRaisesRegex(RuntimeError, "private Sway sockets"):
            with private_device(tools, "zwp_virtual_keyboard_manager_v1"):
                self.fail("Parent Wayland display was accepted for input")

    def test_delayed_batch_needs_new_check(self):
        with self.assertRaisesRegex(ValueError, "fresh foreground"):
            self.observer().key("-k", "e", "-s", "100", "-k", "Return")
        self.run.assert_not_called()

    def test_replaced_container_with_same_pid(self):
        self.tree.side_effect = [[view()], [view(container=43)]]
        with self.assertRaisesRegex(RuntimeError, "foreground"):
            self.observer().key("-k", "e")
        self.run.assert_called_once()

    def test_cleanup_only_owned_process(self):
        command = [sys.executable, "-c", "import time; time.sleep(30)"]
        with tempfile.TemporaryDirectory(dir=".") as directory:
            evidence = Path(directory)
            with wayland.launch(command, os.environ, evidence, evidence / "decoy.log") as decoy:
                with self.assertRaisesRegex(RuntimeError, "foreground"):
                    with wayland.launch(command, os.environ, evidence, evidence / "owned.log") as owned:
                        observer = wayland.Foreground(owned, "PanguEditor", lambda: [view(pid=decoy.pid)], self.run)
                        observer.key("-k", "e")
                self.assertIsNotNone(owned.poll())
                self.assertIsNone(decoy.poll())
                self.run.assert_not_called()


def synthetic_frame(rectangles):
    width = height = 100
    rect = {"x": 0, "y": 0, "width": width, "height": height}
    pixels = bytearray(width * height * 3)
    for x, y, right, bottom, color in rectangles:
        for row in range(y, bottom):
            first = (row * width + x) * 3
            last = (row * width + right) * 3
            pixels[first:last] = bytes.fromhex(color) * (right - x)
    return {"rect": rect, "window_rect": rect}, pixels


class Evidence(unittest.TestCase):
    def test_current_save_error_is_required(self):
        with tempfile.TemporaryDirectory(dir=".") as directory:
            log = Path(directory) / "editor.log"
            expected = b"Scene save failed [/Game/scenes/origin.scene]: Could not save the current scene.\n"
            log.write_bytes(expected)
            offset = log.stat().st_size
            with self.assertRaises(TimeoutError):
                wait_for_save_failure(log, offset, timeout=.01)
            with log.open("ab") as stream:
                stream.write(expected)
            wait_for_save_failure(log, offset, timeout=.1)

    def test_cursor_must_reappear_at_observed_position(self):
        node, without = synthetic_frame([])
        _, visible = synthetic_frame([(65, 65, 76, 76, "ffffff")])
        observer = Mock()
        observer.photograph.side_effect = [(node, b"", without), (node, b"", without), (node, b"", without)]
        self.assertTrue(cursor_visible_at(observer, 70, 70, visible=False))
        observer.photograph.side_effect = [(node, b"", without), (node, b"", visible), (node, b"", without)]
        self.assertTrue(cursor_visible_at(observer, 70, 70, visible=True))
        observer.photograph.side_effect = [(node, b"", without), (node, b"", visible), (node, b"", without)]
        self.assertFalse(cursor_visible_at(observer, 12, 12, visible=True))

    def test_cursor_observation_rejects_background_changing_under_hover(self):
        node, before = synthetic_frame([])
        _, hovered = synthetic_frame([(65, 65, 76, 76, "ffffff")])
        observer = Mock()
        observer.photograph.side_effect = [(node, b"", before), (node, b"", hovered), (node, b"", hovered)]
        self.assertFalse(cursor_visible_at(observer, 70, 70, visible=True))

    def test_door_scan_measures_signed_movement_and_fixed_reference(self):
        def doors(wall, door):
            node, pixels = synthetic_frame([(wall, 30, wall + 16, 42, "ffb433"),
                                            (door, 55, door + 18, 70, "36d28f")])
            return measure_door(node, pixels, (0, 0, 100, 100))

        closed = doors(15, 59)
        opened = doors(15, 67)
        self.assertTrue(door_at(closed, opened, .0756))
        self.assertTrue(door_at(opened, closed, -.0756))
        self.assertFalse(door_at(closed, opened, -.0756))
        self.assertFalse(door_at(closed, doors(19, 67), .0756))
        self.assertFalse(door_at(closed, doors(15, 59), .0756))

    def test_game_and_pie_pose_comparison_rejects_wrong_endpoint(self):
        game = (.45, DoorPose(.2, .59, .16, .18), DoorPose(.2, .666, .16, .18), None)
        correct_pie = (.15, DoorPose(.2, .44, .16, .18), DoorPose(.2, .516, .16, .18), None)
        compare_door_motion(game, correct_pie)
        wrong_pie = (.15, DoorPose(.2, .44, .16, .18), DoorPose(.2, .56, .16, .18), None)
        with self.assertRaisesRegex(RuntimeError, "rendered E/open pose differs"):
            compare_door_motion(game, wrong_pie)

    def test_material_requires_geometry_and_stable_background(self):
        for left, right in (("e82d1c", "ffb433"), ("1e5bde", "36d28f")):
            with self.subTest(left=left, right=right):
                panel = [(22, 22, 48, 78, left), (48, 22, 78, 78, right)]
                node, pixels = synthetic_frame(panel)
                self.assertTrue(material_frame(node, pixels, (left, right)))
                _, pixels = synthetic_frame([(0, 0, 100, 100, "ffffff"), *panel])
                self.assertFalse(material_frame(node, pixels, (left, right)))


if __name__ == "__main__":
    unittest.main(verbosity=2)
