"""Serve the LVGL host demo to a browser on this computer."""

import argparse
import gzip
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import signal
import subprocess


ASSETS = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
    "/style.css": ("style.css", "text/css; charset=utf-8"),
}
ROOT = Path(__file__).resolve().parent
ACTIONS = frozenset("wWtTcxpvqrihH[]")


def commands(payload):
    now = payload["now"]
    events = payload["events"]
    if type(now) is not int or not 0 <= now < 10**15 or not isinstance(events, list):
        raise ValueError("Invalid frame clock")
    lines = []
    for event in events:
        timestamp, action = event
        if (type(timestamp) is not int or not 0 <= timestamp <= now
                or not isinstance(action, str) or action not in ACTIONS):
            raise ValueError("Invalid control event")
        lines.append(f"{timestamp} {action}\n")
    lines.append(f"{now} .\n")
    return "".join(lines).encode("ascii")


class Request(BaseHTTPRequestHandler):
    def valid_host(self):
        if self.headers.get("Host", "").split(":", 1)[0] in {"127.0.0.1", "localhost"}:
            return True
        self.send_error(403)
        return False

    def send_content(self, body, content_type, **headers):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        for name, value in headers.items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if not self.valid_host():
            return
        if self.path not in ASSETS:
            self.send_error(404)
            return
        filename, mime = ASSETS[self.path]
        self.send_content((ROOT / filename).read_bytes(), mime)

    def do_POST(self):
        if not self.valid_host():
            return
        if self.path != "/api/frame":
            self.send_error(404)
            return
        if self.headers.get_content_type() != "application/json":
            self.send_error(415)
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if not 0 < length <= 8192:
                raise ValueError("Invalid request length")
            wire = commands(json.loads(self.rfile.read(length)))
        except (ValueError, TypeError, KeyError):
            self.send_error(400)
            return

        engine = self.server.engine
        try:
            engine.stdin.write(wire)
            engine.stdin.flush()
            header = engine.stdout.readline(2048).strip()
            size = json.loads(header)["size"]
            pixels = engine.stdout.read(size * size * 4)
            if len(pixels) != size * size * 4:
                raise ValueError("Incomplete LVGL frame")
        except (OSError, ValueError, KeyError):
            self.send_error(502, "The LVGL emulator stopped")
            return

        headers = {"X-Dial-State": header.decode("ascii")}
        if pixels:
            pixels = gzip.compress(pixels, compresslevel=1)
            headers["Content-Encoding"] = "gzip"
        self.send_content(pixels, "application/octet-stream", **headers)

    def log_request(self, code="-", size="-"):
        if code != 200:
            super().log_request(code, size)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8746)
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    with subprocess.Popen(
        [str(args.executable.resolve()), "--stream"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    ) as engine, HTTPServer((args.bind, args.port), Request) as server:
        server.engine = engine
        print(f"LVGL mode dial emulator on port {server.server_port}", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            engine.stdin.close()


if __name__ == "__main__":
    main()
