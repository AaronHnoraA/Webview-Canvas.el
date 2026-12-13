#!/usr/bin/env python3
"""Exercise the presented frame, resize, and RPC using a built Counter bundle."""
import json
import os
from pathlib import Path
import selectors
import subprocess
import sys
import tempfile
import time


def run(bundle):
    with tempfile.TemporaryDirectory() as directory:
        frame_dir = Path(directory)
        icu = bundle / "FlutterEmbedder.framework/Resources/icudtl.dat"
        process = subprocess.Popen(
            [bundle / "emacs-flutter-host", bundle / "assets", icu, frame_dir],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )
        try:
            check(process, frame_dir)
            process.stdin.close()
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)


def check(process, frame_dir):
    pending = bytearray()
    lines = []
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)

    def send(command):
        process.stdin.write((command + "\n").encode())
        process.stdin.flush()

    def rpc(envelope):
        send("RPC " + json.dumps({"v": 1, **envelope}, ensure_ascii=False))

    def wait(predicate):
        deadline = time.monotonic() + 7
        while time.monotonic() < deadline:
            for line in lines:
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
        raise AssertionError(f"Expected protocol event, received: {lines!r}")

    def reply(id):
        return json.loads(wait(
            lambda line: line.startswith("RPC ") and json.loads(line[4:]).get("id") == id
        )[4:])

    wait(lambda line: line == "READY 1")
    send("FRAME-CREDIT 1")
    send("VISIBLE 1")
    send("SIZE 1 519 331 1")
    send("FOCUS 1")
    first_frame = wait(lambda line: line.startswith("FRAME ") and line.endswith(" 1 519 331"))
    sequence = int(first_frame.split()[1])
    assert (frame_dir / "frame-1.argb").stat().st_size == 519 * 331 * 4

    envelope = json.loads(wait(lambda line: line.startswith("RPC "))[4:])
    assert envelope["method"] == "demo/echo" and envelope["params"] == "Flutter 你好"
    rpc({"type": "result", "id": envelope["id"], "value": envelope["params"]})
    wait(lambda line: line == "HOST_ECHO=Flutter 你好")
    rpc({"type": "request", "id": 200, "method": "counter/get", "params": None})
    assert reply(200)["value"] == 0

    send("CLICK 259 202")
    wait(lambda line: line == "COUNTER=1")
    send(f"KEY {0x70052} {0x00100000304} ")
    wait(lambda line: line == "COUNTER=2")
    send(f"FRAME-ACK {sequence + 100}")
    rpc({"type": "request", "id": 203, "method": "counter/get", "params": None})
    assert reply(203)["value"] == 2
    assert sum(line.startswith("FRAME ") for line in lines) == 1
    send(f"FRAME-ACK {sequence}")
    wait(lambda line: line.startswith("FRAME ") and int(line.split()[1]) > sequence)
    send("VISIBLE 0")
    send("VISIBLE 1")
    send("SIZE 2 1038 662 2")
    wait(lambda line: line.startswith("FRAME ") and line.endswith(" 2 1038 662"))
    assert (frame_dir / "frame-2.argb").stat().st_size == 1038 * 662 * 4
    rpc({"type": "request", "id": 201, "method": "counter/get", "params": None})
    assert reply(201)["value"] == 2
    rpc({"type": "request", "id": 202, "method": "not_registered", "params": None})
    assert reply(202)["code"] == "method_not_found"
    print("Flutter host frame, Retina viewport, input, visibility and bidirectional RPC passed.")


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve())
