"""在观察器的私有 Wayland 席位发送键码、文字和相对指针事件。"""

from array import array
from contextlib import contextmanager
from pathlib import Path
import os
import socket
import struct
import time


def words(*values):
    return struct.pack(f"={len(values)}I", *values)


def string(value):
    encoded = value.encode() + b"\0"
    return words(len(encoded)) + encoded + b"\0" * (-len(encoded) % 4)


class Connection:
    def __init__(self, connection):
        self.connection = connection
        self.pending = b""
        self.globals = {}
        self.callback = 2

    def send(self, object_id, opcode, payload=b"", *, fd=None):
        message = words(object_id, ((len(payload) + 8) << 16) | opcode) + payload
        if fd is None:
            self.connection.sendall(message)
        elif self.connection.sendmsg([message], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array("i", [fd]))]) != len(message):
            raise RuntimeError("Incomplete virtual keyboard keymap request")

    def event(self):
        while len(self.pending) < 8:
            self.receive()
        object_id, header = struct.unpack_from("=II", self.pending)
        size = header >> 16
        if size < 8 or size % 4:
            raise RuntimeError("Invalid message from private Wayland socket")
        while len(self.pending) < size:
            self.receive()
        payload = self.pending[8:size]
        self.pending = self.pending[size:]
        return object_id, header & 0xFFFF, payload

    def receive(self):
        packet = self.connection.recv(4096)
        if not packet:
            raise RuntimeError("Private Wayland connection closed")
        self.pending += packet

    def sync(self):
        self.callback += 1
        self.send(1, 0, words(self.callback))  # wl_display.sync
        while True:
            object_id, opcode, payload = self.event()
            if object_id == 1 and opcode == 0:  # wl_display.error
                message = payload[12:].rstrip(b"\0")
                raise RuntimeError(f"Private Wayland protocol error: {message!r}")
            if object_id == self.callback and opcode == 0:  # wl_callback.done
                return
            if object_id == 2 and opcode == 0:  # wl_registry.global
                name, length = struct.unpack_from("=II", payload)
                interface = payload[8:8 + length - 1].decode()
                self.globals.setdefault(interface, []).append(name)

    def bind(self, interface, object_id):
        names = self.globals.get(interface, [])
        if len(names) != 1:
            raise RuntimeError(f"Expected one private Wayland {interface} global")
        self.send(2, 0, words(names[0]) + string(interface) + words(1, object_id))


@contextmanager
def private_device(tools, manager):
    runtime = Path(tools["XDG_RUNTIME_DIR"])
    display = tools["WAYLAND_DISPLAY"]
    sway_socket = Path(tools["SWAYSOCK"])
    if (Path(display).name != display or sway_socket.parent != runtime
            or not runtime.name.startswith("pg-") or not sway_socket.is_socket()):
        raise RuntimeError("Virtual input requires the observer's private Sway sockets")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as channel:
        channel.settimeout(3)
        channel.connect(str(runtime / display))
        client = Connection(channel)
        client.send(1, 1, words(2))  # wl_display.get_registry
        client.sync()
        client.bind("wl_seat", 4)
        client.bind(manager, 5)
        client.send(5, 0, words(4, 6))  # create_virtual_keyboard / create_virtual_pointer
        client.callback = 6
        yield client


def timestamp():
    return (time.monotonic_ns() // 1_000_000) % (1 << 32)


def verified_rectangle(view):
    node, _, _ = view.photograph()
    rect = node["rect"]
    if view.require()["rect"] != rect:
        raise RuntimeError("Foreground moved before dispatching virtual input")
    return rect


@contextmanager
def virtual_keyboard(tools, text):
    # US 布局保留 evdev 键码，XKB 的 Control 在固定核心修饰键的第 2 位。
    # 向 XKB 注入普通文本时，虚构键使用未分配的 evdev 码，避免误触物理快捷键。
    numbers = dict(zip("1234567890.-", (*range(2, 12), 52, 12)))
    characters = {char: index for index, char in enumerate(dict.fromkeys(text), start=710) if char not in numbers}
    codes = " ".join(f"<PG{code}> = {code};" for code in characters.values())
    symbols = " ".join(f"key <PG{code}> {{ [ U{ord(char):04X} ] }};" for char, code in characters.items())
    keymap = f'''xkb_keymap {{
        xkb_keycodes {{ include "evdev+aliases(qwerty)" {codes} }};
        xkb_types {{ include "complete" }};
        xkb_compatibility {{ include "complete" }};
        xkb_symbols {{ include "pc+us+inet(evdev)" {symbols} }};
    }};\0'''.encode()
    with private_device(tools, "zwp_virtual_keyboard_manager_v1") as client:
        fd = os.memfd_create("pangu-wayland-keymap")
        try:
            if os.write(fd, keymap) != len(keymap):
                raise RuntimeError("Incomplete virtual keyboard keymap")
            client.send(6, 0, words(1, len(keymap)), fd=fd)  # keymap(XKB_V1)
        finally:
            os.close(fd)
        client.send(6, 2, words(0, 0, 0, 0))  # modifiers
        client.sync()

        def send(view, *, key=None, control=False, text=""):
            # 在同一私有席位存活，不因短命键盘切换而触发 leave/enter、清空编辑控件。
            rect = verified_rectangle(view)

            def send_key(code, down):
                client.send(6, 1, words(timestamp(), code, int(down)))

            if text:
                codes = [numbers[char] if char in numbers else characters[char] - 8 for char in text]
                for code in codes:
                    # 每个完整按键交付后重查窗口与焦点，剩余文本不能排队发送给下一窗口。
                    if view.require()["rect"] != rect:
                        raise RuntimeError("Foreground moved during virtual text dispatch")
                    send_key(code, True)
                    send_key(code, False)
                    client.sync()
                return
            if control:
                send_key(29, True)  # KEY_LEFTCTRL
                client.send(6, 2, words(1 << 2, 0, 0, 0))  # modifiers
            send_key(key, True)
            send_key(key, False)
            if control:
                send_key(29, False)  # KEY_LEFTCTRL
                client.send(6, 2, words(0, 0, 0, 0))
            client.sync()

        yield send


@contextmanager
def virtual_pointer(tools):
    with private_device(tools, "zwlr_virtual_pointer_manager_v1") as client:
        client.sync()

        def move(view, start, end):
            rect = verified_rectangle(view)
            for x, y in (start, end):
                if not (0 <= x < rect["width"] and 0 <= y < rect["height"]):
                    raise RuntimeError(f"Relative pointer target ({x}, {y}) is outside the foreground")
            dx, dy = (end[axis] - start[axis] for axis in (0, 1))
            # 屏幕坐标是有符号 24.8 定点值。相对运动保留拖拽时的 Wayland confinement。
            client.send(6, 0, struct.pack("=Iii", timestamp(), dx * 256, dy * 256))  # motion
            client.send(6, 4)  # frame
            client.sync()

        yield move
