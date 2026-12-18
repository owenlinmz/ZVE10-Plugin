"""Check the browser API against the actual LVGL demo and its mock camera."""

import gzip
import json
import os
from pathlib import Path
import subprocess
import sys
import urllib.request


def check_browser_controls(executable):
    server_path = Path(__file__).resolve().parents[1] / "tools/mode_dial_sim/server.py"
    with subprocess.Popen(
        [sys.executable, str(server_path), executable, "--port", "0"],
        stdout=subprocess.PIPE, text=True, env=dict(os.environ, ZVP_DIAL_CHECK_REDRAW="1"),
    ) as server:
        try:
            banner = server.stdout.readline().strip()
            assert banner.startswith("LVGL mode dial emulator on port "), banner
            port = int(banner.rsplit(" ", 1)[-1])
            check_frames(f"http://127.0.0.1:{port}/api/frame")
        finally:
            server.terminate()
            server.wait(timeout=5)


def check_frames(url):
    images = set()
    def frame(now, events=()):
        request = urllib.request.Request(
            url, json.dumps({"now": now, "events": events}).encode(),
            {"Content-Type": "application/json"},
        )
        with urllib.request.urlopen(request, timeout=3) as response:
            state = json.loads(response.headers["X-Dial-State"])
            pixels = response.read()
            if response.headers.get("Content-Encoding") == "gzip":
                pixels = gzip.decompress(pixels)
            assert len(pixels) == state["size"] ** 2 * 4, state
            if state["moving"]:
                if images:
                    assert state["pixels"] < 65000, state
                    if now <= 300:
                        assert state["direct"] and state["pixels"] < 20000, state
                # Use only the rotating lettering band, excluding hub and pointer.
                images.add(pixels[50 * 320 * 4:103 * 320 * 4])
            return state

    assert frame(100)["category"] == "still"
    assert frame(130, [(120, "v")])["category"] == "movie"
    assert frame(140, [(135, "q")])["category"] == "sq"
    assert frame(160, [(150, "p")])["category"] == "still"
    for now in range(200, 301, 20):
        preview = frame(now, [(now, "w")])
        assert preview["moving"] and preview["angle_mdeg"] == -90 * (now - 200)
        assert preview["candidate"] == "P" and preview["writes"] == 0
    assert len(images) == 6
    assert frame(320, [(310, "W")])["candidate"] == "P"
    settled = frame(940)
    assert settled["phase"] == 0 and settled["active"] == "P" and settled["writes"] == 0, settled

    frame(1900, [(1900, "r")])
    assert frame(1920, [(1910, "q")])["category"] == "sq"
    images.clear()
    for now in range(2000, 5001, 100):
        selection = frame(now, [(2000, "t")] if now == 2000 else [])
        assert selection["moving"] and selection["angle_mdeg"] == 90 * (now - 2000)
        assert selection["active"] == "P" and selection["writes"] == 0
    assert len(images) == 31
    assert selection["candidate"] == "3" and selection["size"], selection
    frame(5020, [(5010, "T"), (5020, "c")])
    for now in range(5045, 6200, 25):
        applied = frame(now)
        if applied["phase"] == 3:
            break
    assert applied["phase"] == 3 and applied["category"] == "sq", applied
    assert applied["exposure"] == "M" and applied["pp"] == 8, applied
    assert applied["active"] == "3" and applied["exact"], applied

    images.clear()
    frame(7000, [(7000, "r")])
    assert frame(7100, [(7100, "i"), (7100, "w")])["reverse"]
    assert frame(7440)["angle_mdeg"] == 30600
    assert frame(7450, [(7450, "W"), (7450, "x")])["writes"] == 0
    frame(7500, [(7500, "h")])
    assert not frame(7999)["wheel"]
    opened = frame(8000)
    assert opened["wheel"] and opened["candidate"] == "P" and not opened["writes"]
    assert frame(8100, [(8010, "H"), (8100, "]")])["candidate"] == "A"
    assert frame(8150, [(8150, "]")])["candidate"] == "S"
    assert frame(8200, [(8200, "[")])["candidate"] == "A"
    assert frame(9400)["writes"] == 0
    assert frame(9420, [(9420, "]")])["candidate"] == "S"
    # Exercise real LVGL partial redraws through the whole slide, both ways.
    forward = [frame(t)["angle_mdeg"] for t in range(9452, 9613, 32)]
    assert 45000 < forward[0] < 61000 and forward[-1] == 90000, forward
    assert all(a < b for a, b in zip(forward, forward[1:])), forward
    assert frame(9630, [(9630, "[")])["candidate"] == "A"
    backward = [frame(t)["angle_mdeg"] for t in range(9662, 9791, 32)]
    assert 74000 < backward[0] < 90000 and 45000 < backward[-1] < 46500, backward
    assert all(a > b for a, b in zip(backward, backward[1:])), backward
    landed = frame(9822)
    assert landed["angle_mdeg"] == 45000 and landed["pixels"] > 0
    assert frame(9850, [(9850, "h")])["writes"] == 1
    final = frame(9950, [(9900, "H")])
    assert final["active"] == "A" and final["writes"] == 1


if __name__ == "__main__":
    check_browser_controls(sys.argv[1])
