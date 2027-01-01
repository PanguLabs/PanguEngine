"""核对受测子进程、原生窗口、呈现序列、双 World 与截图。"""

import argparse
import hashlib
import json
from pathlib import Path
import re
from statistics import median


SCENE_ID = "0" * 28 + "1000"
BASE = ["e82d1c", "ffb433", "1e5bde", "36d28f"]
NEW = "bb37db"
HOT = "20ccea"
FIXED = "de44aa"
LABELS = {
    "author": ["initial", "wrong", "override", "undo", "redo", "refreshed", "author-play"],
    "unsaved": ["unsaved"],
    "reopen": ["saved", "created"],
    "published": ["published"],
    "move": ["before-move", "after-move", "hot"],
    "recovery": ["baseline", "brick", "rejected", "incomplete", "recovered", "fixed",
                 "repack", "rollback", "mesh-pending"],
    "restart": ["mesh-restart"],
    "last": ["last"],
}
DUAL = {label for name, labels in LABELS.items() if name in ("move", "recovery", "restart", "last")
        for label in labels} | {"created", "author-play"}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def image_pixels(path):
    if path.suffix == ".ppm":
        magic, dimensions, maximum, rgb = path.read_bytes().split(b"\n", 3)
        width, height = map(int, dimensions.split())
        require(magic == b"P6" and maximum == b"255" and len(rgb) == width * height * 3, "bad PPM")
    else:
        from PIL import Image
        with Image.open(path) as bitmap:
            width, height = bitmap.size
            rgb = bitmap.convert("RGB").tobytes()

    def sample(x, y):
        values = []
        for row in range(round(y) - 1, round(y) + 2):
            for col in range(round(x) - 1, round(x) + 2):
                require(0 <= col < width and 0 <= row < height, "sample outside picture")
                start = 3 * (row * width + col)
                values.append(rgb[start:start + 3])
        return bytes(median(channel) for channel in zip(*values))

    return width, height, sample


def editor_frame(picture, size):
    width, height, pixel = picture
    scale = width / size[0]
    number = 0
    for bit in range(32):
        color = pixel((7 + 6 * bit) * scale, height - 7 * scale)
        require(min(color) >= 240 or max(color) <= 15, "invalid Editor frame marker")
        if min(color) >= 240:
            number |= 1 << bit
    return number


def capture_row(rows, request, actual):
    row = rows.get(actual)
    require(row and row["capture"] and row["request"] == request, f"no capture receipt for frame {actual}")
    return row


def verify_white(picture):
    width, height, pixel = picture
    colors = [pixel(width * x, height - height * y) for x, y in ((.16, .54), (.34, .54), (.61, .28), (.8, .28))]
    check_colors(colors, ["ffffff"] * 4, False)


def held_frame(log, challenge):
    before, barrier, after = log.partition("game barrier after=120\n")
    require(barrier and "game barrier" not in after and "game held=" not in before, "missing white presentation")
    held = re.findall(r"^game held=([a-f0-9]+) frame=(\d+)$", after, re.M)
    frames = re.findall(r"^origin-scene present-request-progress=(\d+)$", after, re.M)
    require(held == [(challenge, "121")] and frames == ["121"] and after.index("game held=")
            < after.index("origin-scene present-request-progress=121"), "Game frame was not held across capture")
    return int(held[0][1])


def inspect_frame(row, sample, picture):
    label = sample["label"]
    expected = BASE.copy()
    if label in ("override", "redo", "refreshed", "author-play", "saved", "created", "published", "before-move", "after-move", "last"):
        expected[2:] = [NEW] * 2
    if label == "hot":
        expected[2:] = [HOT] * 2
    if label in ("fixed", "repack"):
        expected[2:] = [FIXED] * 2
    width, height, pixel = picture
    if "view" in row:
        sx, sy = row["size"]
        scale = width / sx
        content = round(sy * scale)
        require(0 <= height - content < 150, "wrong client geometry")
        number = editor_frame(picture, row["size"])
        require(number == row["frame"], f"old screenshot {number} for frame {row['frame']}")
        view = row["view"]
        left = width * (1 + view[12] - view[0]) / 2
        top = height - content * (1 + view[13] + view[5]) / 2
        w, h = width * view[0], content * view[5]
    else:
        w, h = width, min(height, round(width * .75))
        left, top = 0, height - h
    require(w > 80 and h > 50 and sample["dual"] == (label in DUAL), "incorrect viewport")
    count = 2 if sample["dual"] else 1
    points = ((.16, .46), (.34, .46), (.61, .72), (.80, .72))
    colors = [pixel(left + (index + x) * w / count, top + y * h)
              for index in range(count) for x, y in points]
    check_colors(colors, expected, sample["dual"])
    return [color.hex() for color in colors]


def records(text, prefix):
    return [json.loads(line[len(prefix):]) for line in text.splitlines() if line.startswith(prefix)]


def verify_log(session, log):
    require(session["exit"] == 0 and "EngineHost shutdown failed" not in log, "unclean host exit")
    if not session["editor"]:
        require("EngineHost closed" in log, "missing Game shutdown")
        require(re.findall(r"^game session=(\w+) pid=(\d+)$", log, re.M)
                == [(session["token"], str(session["pid"]))], "stale Game log")
        frames = re.findall(r"^origin-scene present-request-progress=(\d+)$", log, re.M)
        require(frames == [str(i + 1) for i in range(len(frames))] and len(frames) >= 120
                and f"origin-scene present-requests={len(frames)} " in log and "failures=0" in log, "Game did not present")
        require("barrier" in session, "missing Game confirmation")
        challenge = session["barrier"]["digest"]
        frame = held_frame(log, challenge)
        fences = re.findall(r"^origin fence device=(\d+) serial=(\d+)$", log, re.M)
        require(fences and fences == [(fences[0][0], str(i)) for i in range(1, frame + 2)],
                "Game scene or barrier Fence missing")
        digest = session["samples"][0]["digest"]
        require(log.count(f"game released={challenge} frame={frame} digest={digest}\n") == 1
                and log.index("game released=") > log.index(f"origin-scene present-request-progress={frame}\n"),
                "wrong Game screenshot release")
        return {frame: dict(request=1, frame=frame, session=session["token"])}, {}
    require(re.findall(r"^editor session=(\w+) pid=(\d+)$", log, re.M)
            == [(session["token"], str(session["pid"]))] and log.count("editor drained=true") == 1, "wrong process or drain")
    rows = records(log, "editor present ")
    receipts = records(log, "publication ")
    require(receipts and all(item["session"] == session["token"] for item in receipts), "missing receipts")
    require(rows and rows[0]["request"] == 1, "missing initial presentation")
    for a, b in zip(rows, rows[1:]):
        continuous = (a["capture"] and b["capture"] and b["request"] == a["request"]
                      and b["frame"] == a["frame"] + 1)
        require(continuous or (b["request"] == a["request"] + 1 and b["frame"] > a["frame"]),
                "lost presentation")
    fences = {}
    for device, serial in re.findall(r"^origin fence device=(\d+) serial=(\d+)$", log, re.M):
        fences.setdefault(int(device), []).append(int(serial))
    require(fences and all(values == list(range(1, len(values) + 1)) for values in fences.values())
            and sum(map(len, fences.values())) >= rows[-1]["frame"], "incomplete Fence sequence")
    count = 0
    for device, values in fences.items():
        require(all(count < row["frame"] <= count + len(values) for row in rows if row["device"] == device),
                "unconfirmed submission on device")
        count += len(values)
    require(all(row["device"] in fences and row["session"] == session["token"] for row in rows),
            "missing device or stale row")
    if session["name"] != "restart":
        require(rows[-1]["frame"] == count, "missing final Fence or presentation")
    print(session["name"], f"{len(rows)} presentations observed, fences", {k: len(v) for k, v in fences.items()})
    return {row["frame"]: row for row in rows}, {row["batch"]: row for row in receipts}


def scene_input(receipt):
    directory = Path(receipt["payload"]).parent
    manifest = directory / "deployment.json"
    inputs = directory / "inputs.json"
    require(sha(manifest) == receipt["manifest"], "unbound preview receipt")
    document = json.loads(manifest.read_bytes())
    require(document["batch"] == receipt["batch"] and sha(inputs) == document["inputManifestHash"],
            "unbound preview inputs")
    scenes = [task for task in json.loads(inputs.read_bytes())["tasks"]
              if task[0][6:] == [SCENE_ID, 0]]
    require(len(scenes) == 1 and scenes[0][0][5] == receipt["products"][SCENE_ID][0], "missing scene product")
    return scenes[0][2]["/Game/scenes/origin.scene"]


def saved_ready(row, before, receipt, digest, keys):
    if row["dirty"] or not row["ready"] or row["batch"] == before or row["batch"] != receipt["batch"]:
        return False
    if scene_input(receipt) != digest:
        return False
    for key in keys:
        product = row["products"].get(key)
        if (not product or product["failed"] or not product["accepted"] or product["batch"] != row["batch"]
                or product["hash"] != receipt["products"][key][0]):
            return False
    return True


def verify_save(data, states, publications):
    previous = states["redo"]
    refresh = states["refreshed"]
    play = states["author-play"]
    require(previous["frame"] < refresh["frame"] < play["frame"]
            and previous["preview"] == refresh["preview"] == play["preview"] and not any(refresh["pie"])
            and refresh["batch"] == play["batch"], "Play was not started after the author refresh")
    for label in ("refreshed", "author-play"):
        require(saved_ready(states[label], previous["batch"], publications[label],
                            data["documents"]["saved"][0], (SCENE_ID, data["texture"], data["material"])),
                "missing published, accepted and visible save")
    require(publications["refreshed"]["products"][SCENE_ID][0] != publications["redo"]["products"][SCENE_ID][0]
            and scene_input(publications["saved"]) == data["documents"]["saved"][0],
            "reopen did not use the saved source")


def verify_documents(root, data, saved):
    documents = data["documents"]
    for name, digests in documents.items():
        directory = root / "Documents" / name
        require(digests == [sha(directory / path) for path in ("origin.scene", "panel.prefab")], "document digest mismatch")
    before = documents["initial"]
    for name in ("wrong", "override", "undo", "redo", "clean"):
        require(documents[name] == before, f"unexpected write {name}")
    after = documents["saved"]
    require(after[0] != before[0] and after[1] == before[1], "Save modified prefab or missed scene")
    scene = json.loads((root / "Documents/saved/origin.scene").read_bytes())
    overrides = [entry for entry in scene["overrides"] if entry["top"] == "0" * 28 + "1020"]
    require(len(overrides) == 1 and json.loads(overrides[0]["original"]["json"])
            == {"asset": data["material"], "subId": 0}, "missing material on placement 1020")
    moved = root.parent / "Copy/Assets/Textures/moved.png.meta"
    require(data["meta"] == data["movedMeta"] == sha(moved)
            and json.loads(moved.read_bytes())["asset"] == data["texture"], "texture sidecar changed")
    for label, expected in (("unsaved", before), ("published", after)):
        package = data["packages"][label]
        receipt = json.loads((root / (label + ".json")).read_bytes())
        entry = json.loads((root.parent / "Relocated" / label / "Current.json").read_bytes())
        require(package["scene"] == expected[0] and receipt["batch"] == package["batch"]
                and entry["projectId"] == receipt["projectId"] and entry["target"] == receipt["targetId"]
                and sha(Path(receipt["manifestPath"])) == receipt["manifestHash"]
                and entry["root"] == "Versions/" + package["batch"] + "/CompiledAssets", "wrong deployed batch")


        catalog = entry["catalogs"][0]
        directory = root.parent / "Relocated" / label / entry["root"]
        require(sha(directory / catalog["path"]) == catalog["sha256"], "invalid catalog")
        products = json.loads((directory / catalog["path"]).read_bytes())["products"]
        by_id = {p["asset"]: p for p in products if p["subId"] == 0}
        scene = by_id["0" * 28 + "1000"]
        dependencies = [edge["asset"] for edge in scene["dependencies"]]
        mesh = [edge["asset"] for edge in scene["dependencies"] if edge["kind"] == "Mesh"]
        require(len(mesh) == 2 and mesh[0] == mesh[1], "different meshes in the two placements")
        if label == "unsaved":
            require(data["material"] not in dependencies and data["texture"] not in by_id, "unsaved package leakage")
        else:
            require(data["material"] in dependencies and data["texture"] in
                    [edge["asset"] for edge in by_id[data["material"]]["dependencies"]], "missing material edge")
            for key in (data["material"], data["texture"]):
                require(sha(directory / by_id[key]["member"]) == saved["products"][key]["hash"],
                        "Game product differs from reopened Editor")


def verify_changes(data, states, publications, logs):
    require(re.findall("editor drop accepted=(true|false)", logs["author"]) == ["false", "true"], "wrong drag/drop")
    require(all(states[key]["dirty"] == (key in ("override", "redo")) for key in LABELS["author"]), "dirty mismatch")
    texture, material = data["texture"], data["material"]
    def value(label, key):
        return states[label]["products"][key]
    for label in ("override", "redo", "refreshed", "author-play", "saved", "created", "before-move", "after-move", "hot"):
        for key in (texture, material):
            product = value(label, key)
            require(product["hash"] == publications[label]["products"][key][0] and not product["failed"], "wrong product")
    require(value("before-move", texture)["hash"] == value("after-move", texture)["hash"]
            != value("hot", texture)["hash"], "texture move/hot update")
    rebuilt = [key for key, (_, changed) in publications["hot"]["products"].items()
               if changed and value("hot", key)["kind"] == "Texture"]
    require(rebuilt == [texture], f"unexpected texture conversions {rebuilt}")
    labels = LABELS["recovery"]
    require(len({str((states[k]["preview"], states[k]["pie"])) for k in labels}) == 1, "world changed while playing")
    require(states["recovered"]["device"] > states["rejected"]["device"]
            and logs["recovery"].count("origin reject second scene") == 1, "missing second-scene rejection or recovery")
    require("PanguBuildTool" in states["incomplete"]["diagnostic"], "incomplete source did not fail")
    uploads = re.findall(r"^origin texture device=(\d+) scene=([\d.]+) id=([\d.]+) red=(\d+)$",
                         logs["recovery"], re.M)
    for phase, colors in (("baseline", [30, 209]), ("recovered", [30, 222, 30])):
        device = states[phase]["device"]
        slots = {}
        for generation, scene, index, red in uploads:
            if int(generation) == device:
                slots.setdefault((scene, index), []).append(int(red))
        require(len({scene for scene, _ in slots}) == 2 and len(slots) == 4
                and list(slots.values()).count([232]) == 2 and list(slots.values()).count(colors) == 2,
                f"wrong texture upload history on device {device}: {slots}")
    failed = [k for k, product in states["rejected"]["products"].items() if product["failed"] and product["kind"] == "Texture"]
    require(len(failed) == 1, "expected one rejected texture")
    tile = failed[0]
    require(value("rejected", tile)["hash"] != publications["rejected"]["products"][tile][0], "accepted bad texture")
    versions = [value(k, tile)["revision"] for k in labels]
    require(versions == [1, 1, 1, 1, 1, 2, 2, 3, 3], f"wrong revisions {versions}")
    require(value("baseline", tile)["hash"] == value("rollback", tile)["hash"]
            and value("fixed", tile)["hash"] == value("repack", tile)["hash"]
            and states["fixed"]["batch"] != states["repack"]["batch"], "rollback/repack mismatch")
    pending = [k for k, product in states["mesh-pending"]["products"].items() if product["failed"] and product["kind"] == "Mesh"]
    require(len(pending) == 1 and value("mesh-restart", pending[0])["hash"]
            == publications["mesh-pending"]["products"][pending[0]][0] != value("mesh-pending", pending[0])["hash"],
            "mesh did not follow restart policy")
    uploads = re.findall(r"^origin mesh device=\d+ scene=([\d.]+) id=([\d.]+)$", logs["restart"].split("editor trajectory")[0], re.M)
    require(len({item[0] for item in uploads}) == len(uploads) == 2, f"mesh was not shared {uploads}")
    require("editor close while building" in logs["restart"], "did not drain pending build")
    expected = ["0.482400", "0.514800", "0.547200", "0.514800", "0.482400", "0.450000",
                "0.482400", "0.514800", "0.547200", "0.579600", "0.601200", "0.601200"]
    for button in ("E", "FaceSouth"):
        require(re.findall(rf"^editor {button} x=([\d.]+)$", logs["restart"], re.M) == expected,
                f"wrong fixed-step replay for {button}")
    print("tile revisions", versions, "replay E/FaceSouth 12/12, physical controls not tested")


def verify_projects(root, data, states, publications, logs):
    require(re.fullmatch(r"Recovery-[0-9a-f]{12}", data["recovery"]), "missing fresh recovery project")
    sources = [(root.parent / name).resolve() for name in ("Copy", data["recovery"])]
    require(sources[0] != sources[1], "same physical project")
    for session in data["sessions"]:
        if session["editor"]:
            name = session["name"]
            recovery = name in ("recovery", "restart", "last")
            expected = sources[int(recovery)]
            require(re.findall(r"^editor project=(.+)$", logs[name], re.M) == [expected.as_posix()]
                    and session["home"] == ("RecoveryHome" if recovery else "Home"), "wrong Editor project or HOME")
    initial = publications["initial"]
    baseline = publications["baseline"]
    require(initial["projectId"] == baseline["projectId"] and initial["batch"] != baseline["batch"]
            and scene_input(baseline) == data["documents"]["initial"][0], "wrong recovery batch")
    require({key: value[0] for key, value in initial["products"].items()}
            == {key: value[0] for key, value in baseline["products"].items()}
            and all(value[1] for value in baseline["products"].values()),
            "recovery did not cold-build the original products")
    for label, source in zip(("initial", "baseline"), sources):
        receipt = publications[label]
        payload = Path(receipt["payload"])
        batch, target, project, host = payload.parents[0], payload.parents[4], payload.parents[5], payload.parents[7]
        domain = hashlib.sha256(source.as_posix().encode()).hexdigest()
        database = hashlib.sha256(f"{domain}/{project.name}/{target.name}".encode()).hexdigest()
        require(project.name == receipt["projectId"] and batch.name == receipt["batch"]
                and (host / "DerivedDataCache/NativeProject" / domain).is_dir()
                and (host / "AssetDatabase" / database).is_dir(), "missing isolated native project cache")
        require(all(value["accepted"] and value["batch"] == receipt["batch"]
                    for value in states[label]["products"].values()), "wrong initial accepted source")


def check(root):
    data = json.loads((root / "run.json").read_bytes())
    states, publications, logs = {}, {}, {}
    sessions = data["sessions"]
    digests = set()
    require([s["name"] for s in sessions] == list(LABELS)
            and len({s["token"] for s in sessions}) == len(sessions), "incomplete or stale sessions")
    for session in sessions:
        name = session["name"]
        directory = root / name
        log = logs[name] = (directory / "process.log").read_text(encoding="utf8", errors="replace")
        rows, receipts = verify_log(session, log)
        samples = session["samples"]
        require((directory / "session").read_text(encoding="ascii") == session["token"]
                and session["editor"] == (name not in {"unsaved", "published"}), "session mismatch")
        require([sample["label"] for sample in samples] == LABELS[name], "missing screenshot")
        previous = 0
        for sample in samples:
            label = sample["label"]
            if session["editor"]:
                row = capture_row(rows, sample["request"], sample["frame"])
            else:
                white = session["barrier"]
                require(white["pid"] == session["pid"] and white["window"] == session["window"]
                        and white["digest"] == sha(directory / white["file"]), "wrong barrier owner")
                verify_white(image_pixels(directory / white["file"]))
                row = next(iter(rows.values()))
            states[label] = row
            identity(session, row, sample, previous, digests)
            previous = row["frame"]
            path = directory / sample["file"]
            require(path.stem == label and sha(path) == sample["digest"] and previous == sample["frame"], "stale capture")
            if session["editor"]:
                require(row["ready"] and all(row["preview"]) and row["scene"] == "/Game/scenes/origin.scene",
                        "scene not ready")
                receipt = publications[label] = receipts[row["batch"]]
                manifest = Path(receipt["payload"]).parent / "deployment.json"
                document = json.loads(manifest.read_bytes())
                require(sha(manifest) == receipt["manifest"] and document["batch"] == row["batch"]
                        and document["projectId"] == receipt["projectId"],
                        "invalid preview manifest")
            inspect_frame(row, sample, image_pixels(path))
    verify_documents(root, data, states["saved"])
    verify_projects(root, data, states, publications, logs)
    verify_save(data, states, publications)
    verify_changes(data, states, publications, logs)
    print(len(sessions), "sessions and", len(states), "scene pictures plus two Game barriers verified")



def require(condition, message):
    if not condition:
        raise ValueError(message)


def identity(session, state, sample, previous, digests):
    require(session["pid"] == sample["pid"] > 0 and session["window"] == sample["window"] > 0,
            "wrong window owner")
    require(session["token"] == sample["session"] == state["session"], "stale process log")
    require(state["frame"] == sample["frame"] > previous and state["request"] == sample["request"], "no new presentation")
    require(sample["digest"] not in digests, "reused screenshot")
    digests.add(sample["digest"])
    if sample["dual"]:
        require(state["preview"] != state["pie"] and all(state["preview"]) and all(state["pie"])
                and state["preview"][0] == state["pie"][0], "missing or unrelated World")


def check_colors(pixels, expected, dual):
    target = [bytes.fromhex(value) for value in expected] * (2 if dual else 1)
    require(len(pixels) == len(target) and all(
        all(abs(a - b) <= 4 for a, b in zip(actual, wanted, strict=True))
        for actual, wanted in zip(pixels, target, strict=True)), f"unexpected viewport colors {pixels}")


def self_test():
    session = dict(pid=67, window=123, token="new")
    state = dict(session="new", frame=5, request=4, preview=[3, 1, 1], pie=[3, 2, 1])
    sample = dict(session="new", pid=67, window=123, digest="fresh", request=4, frame=5, dual=True)
    identity(session, state, sample, 4, {"old"})
    color = bytes.fromhex("e82d1c")
    check_colors([color, color], ["e82d1c"], True)
    capture = {frame: dict(state, frame=frame, capture=True) for frame in (5, 6)}
    require(capture_row(capture, 4, 6)["frame"] == 6, "retry lost its own receipt")
    held = "game barrier after=120\ngame held=aaaa frame=121\norigin-scene present-request-progress=121\n"
    require(held_frame(held, "aaaa") == 121, "missing held frame")
    game = dict(sample, frame=121, dual=False)
    stale = dict(dirty=False, ready=True, batch="before")
    require(not saved_ready(stale, "before", {"batch": "before"}, "", ()), "accepted an old Save publication")
    for name, reject in (
        ("same recovery directory", lambda: verify_projects(Path("."), {"recovery": "Copy"}, {}, {}, {})),
        ("early Game frame", lambda: identity(session, dict(state, frame=held_frame(held, "aaaa")),
                                             dict(game, frame=1), 0, set())),
        ("Game advanced during capture", lambda: held_frame(held + "origin-scene present-request-progress=122\n", "aaaa")),
        ("delayed retry mislabeled as first frame", lambda: identity(
            session, capture_row(capture, 4, 6), sample, 0, set())),
        ("retry from another request", lambda: capture_row(capture, 3, 6)),
        ("reused screenshot", lambda: identity(session, state, sample, 4, {"fresh"})),
        ("wrong window", lambda: identity(session, state, dict(sample, window=33), 4, set())),
        ("wrong PID", lambda: identity(session, state, dict(sample, pid=66), 4, set())),
        ("previous session", lambda: identity(session, dict(state, session="stale"), sample, 4, set())),
        ("no presentation", lambda: identity(session, state, sample, 5, set())),
        ("same world", lambda: identity(session, dict(state, pie=state["preview"]), sample, 4, set())),
        ("one-sided change", lambda: check_colors([color, b"old"], ["e82d1c"], True)),
    ):
        try:
            reject()
        except ValueError:
            print(f"rejected {name}")
        else:
            raise AssertionError(f"accepted {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    actions = parser.add_mutually_exclusive_group(required=True)
    actions.add_argument("--self-test", action="store_true")
    actions.add_argument("--check", type=Path)
    args = parser.parse_args()
    if args.self_test:
        self_test()
    else:
        check(args.check.resolve())
