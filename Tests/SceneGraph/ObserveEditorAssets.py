"""用已部署的 Editor、PIE 和独立 Game 生成可离线核验的窗口观察。"""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import uuid
import zlib

from EditorAssetEvidence import (SCENE_ID, records, saved_ready, capture_row, check, editor_frame, held_frame, image_pixels, inspect_frame,
                                 require, sha, verify_white)
from ObserveWaylandEditor import capture_asset, foreground, launch, nested_sway, output_scale, wait_for

HERE = Path(__file__).resolve().parent
SCENE = "/Game/Scenes/origin.scene"
TARGET = "0" * 28 + "1000/" + "0" * 28 + "1020#" + "0" * 28 + "2001"
TEXTURE = "/Game/Textures/azure.png"
MATERIAL = "/Game/Materials/azure.material"
SUFFIX = ".exe" if os.name == "nt" else ""


def png(color, *, fresh=False):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))
    # 热替换必须触发本轮转换。仅改变 PNG 文本元数据，保持像素和生成的纹理字节不变。
    marker = chunk(b"tEXt", b"Run\0" + uuid.uuid4().hex.encode("ascii")) if fresh else b""
    row = b"\0" + bytes.fromhex(color) * 16
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0))
            + marker + chunk(b"IDAT", zlib.compress(row * 16)) + chunk(b"IEND", b""))


def install(path, data):
    temp = path.with_name(path.name + ".pending")
    temp.write_bytes(data)
    temp.replace(path)


def rename_pair(path, target):
    path.rename(target)
    path.with_suffix(".png.meta").rename(target.with_suffix(".png.meta"))


def read(path):
    return json.loads(path.read_bytes())


class Run:
    def __init__(self, root, tools, editor, game_graph, jobs, recovery, observer):
        self.root = root
        self.source = root / "Copy"
        self.recovery_source = recovery
        self.home = root / "Home"
        self.assets = self.source / "Assets"
        self.scene = self.assets / "Scenes/origin.scene"
        self.prefab = self.assets / "Prefabs/panel.prefab"
        self.tools = tools
        self.editor = editor
        self.graph = game_graph
        self.jobs = jobs
        self.observer = observer
        self.evidence = root / "Observe"
        self.evidence.mkdir()
        self.data = {"sessions": [], "documents": {}, "packages": {}, "recovery": recovery.name}
        self.baseline = self.source_snapshot(self.source)
        require(self.baseline == self.source_snapshot(recovery), "recovery source was not a clean copy")

    @staticmethod
    def source_snapshot(project):
        files = [project / "Project.toml", project / "AssetStage.json", project / "Engine.commit",
                 *(p for p in (project / "Assets").rglob("*") if p.is_file())]
        return {p.relative_to(project).as_posix(): sha(p) for p in files}

    def record(self, name):
        directory = self.evidence / "Documents" / name
        directory.mkdir(parents=True)
        for path in (self.scene, self.prefab):
            shutil.copyfile(path, directory / path.name)
        self.data["documents"][name] = [sha(self.scene), sha(self.prefab)]

    def build(self, label):
        before = sha(self.scene)
        with (self.evidence / (label + ".log")).open("wb") as log:
            subprocess.run(["cmake", "--build", self.graph, "--parallel", self.jobs, "--target", "OriginGameDeployGame"],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=1800)
        receipt = self.graph / "Generated/AssetStage/Deploy/LatestReceipt.json"
        details = read(receipt)
        original = Path(details["deploymentRoot"])
        target = self.root / "Relocated" / label
        target.parent.mkdir(exist_ok=True)
        original.rename(target)
        shutil.copyfile(receipt, self.evidence / (label + ".json"))
        require(before == sha(self.scene), "Game build edited the scene")
        self.data["packages"][label] = {"scene": before, "batch": details["batch"]}
        print("relocated", label, target, flush=True)

    def standalone(self, label):
        source = self.source
        hidden = self.root / "Offline"
        source.rename(hidden)
        try:
            executable = self.root / "Relocated" / label / ("OriginGame" + SUFFIX)
            with window(self, label, executable) as app:
                app.picture(label)
        finally:
            hidden.rename(source)

    def author(self):
        external = self.root / "azure.png"
        external.write_bytes(png("bb37dbff"))
        self.record("initial")
        with window(self, "author") as app:
            app.wait(lambda row: row["ready"] and row["batch"])
            app.picture("initial")
            app.click("Import file")
            app.fill("From", external.as_posix())
            app.fill("To", TEXTURE)
            app.click("Import as new")
            app.click("Confirm batch")
            texture = self.assets / "Textures/azure.png"
            app.wait(lambda _: texture.with_suffix(".png.meta").is_file())
            app.filter("azure.png")
            app.click("actions:" + TEXTURE)
            app.fill("Target", MATERIAL)
            app.click("Create base color material")
            app.click("Confirm batch")
            material = self.assets / "Materials/azure.material"
            app.wait(lambda _: material.is_file())
            doc = read(material)
            require(sha(texture) == sha(external), "imported bytes differ from source")
            self.data["material"] = doc["asset"]
            self.data["texture"] = doc["baseColorTexture"]
            app.click(TARGET)
            app.drag(TEXTURE)
            require(not app.row["dirty"] and "editor drop accepted=false" in app.log(), "wrong drop was not rejected")
            self.record("wrong")
            app.picture("wrong")
            app.filter("azure.material")
            app.drag(MATERIAL)
            app.wait(lambda row: row["dirty"] and self.data["material"] in row["products"] and row["ready"])
            self.record("override")
            app.picture("override")
            app.click("Undo")
            app.wait(lambda row: not row["dirty"] and row["ready"])
            self.record("undo")
            app.picture("undo")
            app.click("Redo")
            app.wait(lambda row: row["dirty"] and row["ready"])
            app.picture("redo")
            self.record("redo")
            self.build("unsaved")
            previous = app.row["batch"]
            app.click("Save")
            app.wait(lambda row: not row["dirty"] and row["ready"] and sha(self.scene) != self.data["documents"]["initial"][0])
            self.record("saved")

            def refreshed(row):
                receipts = records(app.log(), "publication ")
                return receipts and saved_ready(row, previous, receipts[-1], self.data["documents"]["saved"][0],
                                                (SCENE_ID, self.data["texture"], self.data["material"]))

            app.wait(refreshed)
            app.picture("refreshed")
            app.play()
            app.picture("author-play")
        self.standalone("unsaved")
        with window(self, "reopen") as app:
            app.wait(lambda row: row["ready"] and self.data["texture"] in row["products"])
            app.picture("saved")
            app.play()
            app.picture("created")
        self.build("published")
        self.standalone("published")
        with window(self, "move") as app:
            app.wait(lambda row: row["ready"] and self.data["texture"] in row["products"])
            app.play()
            app.picture("before-move")
            target = texture.with_name("moved.png")
            sidecar = texture.with_suffix(".png.meta")
            require(read(sidecar)["asset"] == self.data["texture"], "wrong material reference")
            self.data["meta"] = sha(sidecar)
            app.change(lambda: rename_pair(texture, target))
            self.data["movedMeta"] = sha(target.with_suffix(".png.meta"))
            app.picture("after-move")
            app.change(lambda: install(target, png("20cceaff", fresh=True)))
            app.picture("hot")
        # 不在原工程回填资产。第二套图的独立 HOME 和项目根均由宿主清单复核。
        self.source = self.recovery_source
        self.home = self.root / "RecoveryHome"
        self.assets = self.source / "Assets"
        self.scene = self.assets / "Scenes/origin.scene"
        self.prefab = self.assets / "Prefabs/panel.prefab"
        require(self.baseline == self.source_snapshot(self.source), "first group contaminated recovery source")
        self.record("clean")

    def recovery(self):
        textures = self.assets / "Textures"
        brick, moved, tile = (textures / name for name in ("brick.png", "moved.png", "tile.png"))
        original = tile.read_bytes()
        wall = self.assets / "Meshes/wall-data.bin"
        with window(self, "recovery") as app:
            app.wait(lambda row: row["batch"] and row["ready"])
            app.play()
            app.picture("baseline")
            app.change(lambda: rename_pair(brick, moved))
            app.picture("brick")
            (app.dir / "advance-rejected").touch()
            app.change(lambda: install(tile, png("d153aaff")), failure=True)
            app.picture("rejected")
            (app.dir / "draw-rejected").touch()
            install(tile, b"partial PNG")
            app.wait(lambda row: bool(row["diagnostic"]) and "previous" not in row["diagnostic"].splitlines()[0])
            app.picture("incomplete")
            device = app.row["device"]
            app.command(reopen=True)
            app.wait(lambda row: row["device"] > device and row["ready"] and all(row["pie"]))
            app.picture("recovered")
            app.change(lambda: install(tile, png("de44aaff")))
            app.picture("fixed")
            app.change(lambda: rename_pair(moved, brick))
            app.picture("repack")
            app.change(lambda: install(tile, original))
            app.picture("rollback")
            mesh = bytearray(wall.read_bytes())
            x = struct.unpack_from("<f", mesh)[0]
            struct.pack_into("<f", mesh, 0, x * 0.99)
            app.change(lambda: install(wall, mesh), failure=True)
            app.picture("mesh-pending")
        with window(self, "restart") as app:
            app.wait(lambda row: row["batch"] and row["ready"])
            app.play()
            app.picture("mesh-restart")
            for control in ("E", "FaceSouth"):
                if control == "FaceSouth":
                    app.click("Stop")
                    app.wait(lambda row: not any(row["pie"]))
                    app.play()
                app.command(replay=control)
                app.wait(lambda _: f"editor trajectory {control} steps=12" in app.log())
            app.command(drain=True)
            install(tile, png("bb37dbff"))
            app.draining = True
        with window(self, "last") as app:
            app.wait(lambda row: row["batch"] and row["ready"])
            app.play()
            app.picture("last")

    def execute(self):
        self.author()
        self.recovery()
        (self.evidence / "run.json").write_text(json.dumps(self.data, indent=2), encoding="utf8")
        check(self.evidence)


class Window:
    def __init__(self, run, name, is_editor):
        self.run = run
        self.dir = run.evidence / name
        self.dir.mkdir()
        self.editor = is_editor
        self.request = 0
        self.row = {}
        self.draining = False
        self.token = uuid.uuid4().hex
        self.session = {"name": name, "token": self.token, "editor": is_editor, "samples": []}
        run.data["sessions"].append(self.session)
        (self.dir / "session").write_text(self.token, encoding="ascii")
        if not is_editor:
            (self.dir / "observe-scenes").touch()

    def log(self):
        return (self.dir / "process.log").read_text(encoding="utf8", errors="replace")

    def command(self, **kwargs):
        self.request += 1
        install(self.dir / f"{self.request}.command", json.dumps(dict(kwargs, session=self.token)).encode())
        deadline = time.monotonic() + 45
        while time.monotonic() < deadline:
            self.running()
            lines = self.log().splitlines()
            for line in reversed(lines):
                if line.startswith("editor present ") and line.endswith("}"):
                    row = json.loads(line[15:])
                    if row["request"] == self.request:
                        require(row["session"] == self.token, "stale acknowledgment")
                        self.row = row
                        return
                    break
            time.sleep(.02)
        raise TimeoutError(f"Editor missing receipt {self.request} {kwargs} in {self.dir}")

    def wait(self, predicate, timeout=60):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.command()
            if predicate(self.row):
                return
            time.sleep(.15)
        raise TimeoutError(f"State timeout at {self.dir}, {self.row.get('diagnostic')}, {self.row.get('controls')}")

    def point(self, key):
        self.wait(lambda r: key.lower() in (item.lower() for item in r["controls"]), 12)
        x, y = next(pos for item, pos in self.row["controls"].items() if item.lower() == key.lower())
        return {"x": x, "y": y}

    def click(self, key):
        print("click", key, flush=True)
        self.command(**self.point(key))
        self.command(down=True)
        self.command(down=False)
        self.command()

    def fill(self, key, text):
        self.click(key)
        self.command(select=True)
        self.command(select=False)
        self.command(text=text)
        self.command()

    def filter(self, text):
        self.fill("AssetSearch", text)
        self.wait(lambda row: [key.lower() for key in row["controls"] if key.startswith("/Game/")]
                  == [("/Game/Textures/" if text.endswith(".png") else "/Game/Materials/").lower() + text])

    def drag(self, key):
        target = self.point("Material")
        origin = self.point(key)
        self.command(**origin)
        self.command(down=True)
        self.command(x=origin["x"] + 12, y=origin["y"])
        self.command(**target)
        self.command()
        self.command(down=False)
        self.command(x=4, y=4)

    def play(self):
        self.click("Play")
        self.wait(lambda row: all(row["pie"]) and row["ready"])

    def change(self, action, failure=False):
        before = self.row["batch"]
        action()
        self.wait(lambda r: r["batch"] != before and r["ready"]
                  and any(p["failed"] for p in r["products"].values()) == failure)

    def running(self):
        require(self.process.poll() is None, f"early exit in {self.dir}: {self.log()[-900:]}")

    def photograph(self, label):
        path = self.dir / (label + self.extension)
        if path.exists():
            path.unlink()
        pid, handle = self.capture(label)
        require(pid == self.session["pid"] and handle == self.session["window"], "window switched")
        return dict(label=label, pid=pid, window=handle, session=self.token, file=path.name,
                    digest=sha(path)), image_pixels(path)

    def game_checkpoint(self, deadline):
        while time.monotonic() < deadline:
            self.running()
            if "game barrier after=120\n" not in self.log():
                time.sleep(.05)
                continue
            receipt, picture = self.photograph("barrier")
            try:
                verify_white(picture)
            except ValueError:
                time.sleep(.1)
                continue
            self.session["barrier"] = receipt
            install(self.dir / "advance", receipt["digest"].encode())
            while time.monotonic() < deadline:
                self.running()
                log = self.log()
                if "origin-scene present-request-progress=121\n" in log:
                    frame = held_frame(log, receipt["digest"])
                    self.row = dict(request=1, frame=frame, session=self.token)
                    return
                time.sleep(.05)
            break
        raise TimeoutError("no Game capture barrier")

    def receipt_for_picture(self, picture):
        number = editor_frame(picture, self.row["size"])
        rows = {}
        for line in reversed(self.log().splitlines()):
            if line.startswith("editor present ") and line.endswith("}"):
                row = json.loads(line[15:])
                if row["frame"] <= number:
                    rows[row["frame"]] = row
                    break
        return capture_row(rows, self.request, number)

    def picture(self, label):
        deadline = time.monotonic() + 45
        if self.editor:
            self.command(capture=True)
        else:
            self.game_checkpoint(deadline)
        while time.monotonic() < deadline:
            self.running()
            sample, picture = self.photograph(label)
            try:
                if self.editor:
                    self.row = self.receipt_for_picture(picture)
                sample.update(request=self.row["request"], frame=self.row["frame"], dual=any(self.row.get("pie", [])))
                colors = inspect_frame(self.row, sample, picture)
            except ValueError as error:
                print("retry", label, error, flush=True)
                time.sleep(.1)
                continue
            self.session["samples"].append(sample)
            print(label, sample["pid"], sample["window"], sample["frame"], colors, flush=True)
            if self.editor:
                self.command()
            return
        raise TimeoutError(f"No matching pixels for {label} in {self.dir}")

    def finish(self):
        if not self.draining:
            if self.editor:
                self.command(close=True)
            else:
                install(self.dir / "release", self.session["samples"][0]["digest"].encode())
        if sys.platform == "darwin":
            self.process.stdin.close()
        require(self.process.wait(timeout=60) == 0, f"abnormal exit in {self.dir}")
        self.session["exit"] = 0


def camera(app, helper):
    def response():
        line = helper.stdout.readline()
        require(re.fullmatch(r"\d+ \d+\s*", line), f"native observer failed {line!r}")
        return tuple(map(int, line.split()))

    def sample(name):
        helper.stdin.write(name + "\n")
        helper.stdin.flush()
        return response()

    app.extension = ".png"
    app.capture = sample
    return response()


@contextmanager
def window(run, name, executable=None):
    app = Window(run, name, executable is None)
    kind = "editor" if app.editor else "game"
    args = ([run.editor, "--project", run.source / "Project.toml", "--edit-scene", SCENE] if app.editor
            else [executable, "--scene", SCENE])
    env = dict(run.tools, PANGU_EDITOR_LAYOUT_PATH=str(app.dir / "layout.ini"))
    if app.editor:
        env.update(HOME=str(run.home), USERPROFILE=str(run.home), CFFIXED_USER_HOME=str(run.home),
                   XDG_CONFIG_HOME=str(run.home / "Config"), XDG_CACHE_HOME=str(run.home / "Cache"))
        app.session["home"] = run.home.name
    print("starting", name, args, flush=True)
    if sys.platform == "darwin":
        with subprocess.Popen([run.observer, "--asset-observe", kind, *args], env=env, cwd=app.dir,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as process:
            app.process = process
            app.session["pid"], app.session["window"] = camera(app, process)
            try:
                yield app
                app.finish()
            finally:
                process.stdin.close()
        return
    with launch(args, env, app.dir, app.dir / "process.log") as process:
        app.process = process
        app.session["pid"] = process.pid
        if os.name == "nt":
            cmd = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
                   "-File", HERE / "ObserveInteractiveEditor.ps1", "-Phase", "Asset", "-AssetPid",
                   str(process.pid), "-Executable", args[0], "-Project", kind, "-Evidence", app.dir]
            with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as helper:
                try:
                    owner, handle = camera(app, helper)
                    require(owner == process.pid, "observer bound a different process")
                    app.session["window"] = handle
                    yield app
                    app.finish()
                finally:
                    helper.stdin.close()
                    helper.wait(timeout=10)
        else:
            view = foreground(process, "PanguEditor" if app.editor else "PanguGame", env)
            app.session["window"] = view.require()["id"]
            if name == "author":
                output_scale(view, 1)
            width, height = (1120, 720) if app.editor else (640, 480)
            view.control(f"resize set width {width} px height {height} px")
            wait_for("asset client size", lambda: (view.require()["window_rect"]["width"],
                                                   view.require()["window_rect"]["height"]) == (width, height))
            view.control("move position center")
            app.extension = ".ppm"
            app.capture = lambda label: capture_asset(view, app.dir, label)
            yield app
            app.finish()


def observe(root, editor, graph, jobs, recovery, observer):
    if sys.platform.startswith("linux"):
        with tempfile.TemporaryDirectory(prefix="pg-", dir=os.environ["XDG_RUNTIME_DIR"]) as runtime:
            # 保持私有键盘席位，确保实际 PIE 上下文可获得原生键盘焦点。
            with nested_sway(Path(runtime), root / "compositor.log", input_tools=True) as env:
                Run(root, env, editor, graph, jobs, recovery, observer).execute()
    else:
        Run(root, dict(os.environ), editor, graph, jobs, recovery, observer).execute()


if __name__ == "__main__":
    observe(Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4], Path(sys.argv[5]), sys.argv[6] if len(sys.argv) > 6 else '')
