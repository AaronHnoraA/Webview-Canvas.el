#!/usr/bin/env python3
"""Exercise the presented frame, resize, and RPC using a built Counter bundle."""
import argparse
import json
import os
from pathlib import Path
import selectors
import subprocess
import tempfile
import time


def run(bundle, rgba=False, mapped=False, metal=False):
    with tempfile.TemporaryDirectory() as directory:
        frame_dir = Path(directory)
        icu = bundle / "FlutterEmbedder.framework/Resources/icudtl.dat"
        env = dict(os.environ)
        if metal:
            env.pop("EMACS_FLUTTER_SOFTWARE", None)
        else:
            env["EMACS_FLUTTER_SOFTWARE"] = "1"
        process = subprocess.Popen(
            [bundle / "emacs-flutter-host", bundle / "assets", icu, frame_dir],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            env=env,
        )
        try:
            check(process, frame_dir, rgba, mapped, metal)
            process.stdin.close()
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)


def check(process, frame_dir, rgba, mapped, metal):
    pending = bytearray()
    lines = []
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)

    def send(command):
        process.stdin.write((command + "\n").encode())
        process.stdin.flush()

    def rpc(envelope):
        send("RPC " + json.dumps({"v": 1, **envelope}, ensure_ascii=False))

    def wait(predicate, start=0):
        deadline = time.monotonic() + 7
        while time.monotonic() < deadline:
            for line in lines[start:]:
                if predicate(line):
                    return line
            if selector.select(.1):
                data = os.read(process.stdout.fileno(), 65536)
                if not data:
                    break
                pending.extend(data)
                while b"\n" in pending:
                    line, rest = pending.split(b"\n", 1)
                    lines.append(line.decode())
                    pending[:] = rest
        raise AssertionError(f"Expected protocol event, received: {lines[-24:]!r}")

    def reply(id):
        return json.loads(wait(
            lambda line: line.startswith("RPC ") and json.loads(line[4:]).get("id") == id
        )[4:])

    capability = "METAL" if metal else "RGBA8"
    wait(lambda line: line.startswith("CAPABILITIES ") and capability in line.split())
    wait(lambda line: line == "READY 1")
    if rgba:
        send("PIXEL-FORMAT RGBA8")
    send("FRAME-CREDIT 1")
    if mapped:
        send("FRAME-MMAP 1")
    send("VISIBLE 1")
    send("SIZE 1 519 331 1")
    send("FOCUS 1")
    def frame_at(generation, width, height):
        return wait(lambda line: line.startswith("FRAME ") and
                    line.split()[2:5] == [str(generation), str(width), str(height)])

    def frame_path(line):
        parts = line.split()
        slot = "-" + parts[5] if mapped else ""
        return frame_dir / f"frame-{parts[2]}{slot}.argb"

    first_frame = frame_at(1, 519, 331)
    if metal and mapped:
        wait(lambda line: line == "TRANSFER METAL-BLIT")
    sequence = int(first_frame.split()[1])
    frame_file = frame_path(first_frame)
    frozen = frame_file.read_bytes() if mapped else None
    assert frame_file.stat().st_size == 519 * 331 * 4
    with frame_file.open("rb") as frame:
        frame.seek((3 * 519 + 3) * 4)
        expected = (0x14, 0x18, 0x27, 0xFF) if rgba else (0x27, 0x18, 0x14, 0xFF)
        assert frame.read(4) == bytes(expected), "The frame has an incorrect pixel layout"

    envelope = json.loads(wait(lambda line: line.startswith("RPC "))[4:])
    assert envelope["method"] == "demo/echo" and envelope["params"] == "Flutter 你好"
    rpc({"type": "result", "id": envelope["id"], "value": envelope["params"]})
    wait(lambda line: line == "HOST_ECHO=Flutter 你好")
    rpc({"type": "request", "id": 200, "method": "counter/get", "params": None})
    assert reply(200)["value"] == 0

    send("POINTER down 1 259 202")
    send("POINTER up 1 259 202")
    wait(lambda line: line == "COUNTER=1")
    send(f"KEY {0x70052} {0x00100000304} ")
    wait(lambda line: line == "COUNTER=2")
    send(f"FRAME-ACK {sequence + 100}")
    rpc({"type": "request", "id": 203, "method": "counter/get", "params": None})
    assert reply(203)["value"] == 2
    assert sum(line.startswith("FRAME ") for line in lines) == 1
    if mapped:
        assert frame_file.read_bytes() == frozen, "Pending frame was overwritten before ACK"
    send(f"FRAME-ACK {sequence}")
    second_frame = wait(lambda line: line.startswith("FRAME ") and int(line.split()[1]) > sequence)
    if mapped:
        assert frame_path(second_frame) != frame_file
    send("POINTER down 1 8 12")
    send("POINTER move 1 12 18")
    send("POINTER up 1 12 18")
    wait(lambda line: line == "MOVE=12.0,18.0")
    send("SCROLL 400 200 0.25 -1.75")
    wait(lambda line: line == "SCROLL=0.25,-1.75")
    start = len(lines)
    send("POINTER down 1 260 264")
    send("POINTER up 1 260 264")
    wait(lambda line: line.startswith("TEXTINPUT ") and
         json.loads(line[10:]).get("method") == "TextInput.show", start)
    client = None
    for line in lines:
        if line.startswith("TEXTINPUT "):
            message = json.loads(line[10:])
            if message["method"] == "TextInput.setClient":
                client = message["args"][0]
            elif message["method"] == "TextInput.clearClient":
                client = None
    assert client is not None
    send("TEXTINPUT " + json.dumps({
        "method": "TextInputClient.updateEditingState",
        "args": [client, {"text": "中🤔", "selectionBase": 3, "selectionExtent": 3,
                          "selectionAffinity": "TextAffinity.downstream",
                          "selectionIsDirectional": False, "composingBase": -1, "composingExtent": -1}],
    }, ensure_ascii=False))
    rpc({"type": "request", "id": 204, "method": "counter/input", "params": None})
    assert reply(204)["value"] == "中🤔"
    send(f"KEY-MOD 2 {0x70050} {0x00100000302}")
    wait(lambda line: line == "LEFT_SHIFT=true")
    send("VISIBLE 0")
    send("VISIBLE 1")
    send("SIZE 2 1038 662 2")
    assert frame_path(frame_at(2, 1038, 662)).stat().st_size == 1038 * 662 * 4
    rpc({"type": "request", "id": 201, "method": "counter/get", "params": None})
    assert reply(201)["value"] == 2
    rpc({"type": "request", "id": 202, "method": "not_registered", "params": None})
    assert reply(202)["code"] == "method_not_found"
    send("SIZE 3 1038 662 2")
    third_frame = frame_at(3, 1038, 662)
    third_path = frame_path(third_frame)
    assert third_path.is_file()
    assert "FRAME-RELEASE" in wait(lambda line: line.startswith("CAPABILITIES ")).split()
    send("VISIBLE 0 RELEASE")
    rpc({"type": "request", "id": 205, "method": "counter/get", "params": None})
    assert reply(205)["value"] == 2
    assert not third_path.exists(), "The suspended viewport still owns its frame file"
    send("VISIBLE 1")
    send("SIZE 4 1038 662 2")
    restored = frame_path(frame_at(4, 1038, 662))
    assert restored.stat().st_size == 1038 * 662 * 4
    rpc({"type": "request", "id": 206, "method": "counter/get", "params": None})
    assert reply(206)["value"] == 2


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--metal", action="store_true",
                        help="also test Metal from a macOS graphical login session")
    args = parser.parse_args()
    bundle = args.bundle.resolve()
    run(bundle)
    run(bundle, rgba=True)
    run(bundle, rgba=True, mapped=True)
    if args.metal:
        run(bundle, mapped=True, metal=True)
    print("Flutter frames, frame credit, Retina, input, visibility and RPC passed.")
