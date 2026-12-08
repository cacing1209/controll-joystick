"""Test receiver for the controller's HTTP POST uplink.

    python server.py                                   # http://0.0.0.0:8080
    python server.py --port 8443 --cert fullchain.pem --key privkey.pem   # HTTPS directly

Endpoint: POST /api/controller/message  body: any JSON object built by the device. Button payloads from
controller_slave are decoded and tracked per slave:
    {"b":"u","v":1,"m":"AA:BB:CC:DD:EE:FF","t":"d"}
    b: u/d/l/r joystick, a/b/c/e momentary button   v: 1 pressed, 0 released
    m: slave MAC                                   t: d digital, a analog
Other objects (e.g. the controller's {"sensor":"ping",...}) are logged unchanged.
Every accepted message is printed and appended to messages.jsonl.
GET / shows the current button state per slave and the last messages (for a quick check from a browser).
"""
import argparse
import json
import os
import ssl
import threading
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PATH = "/api/controller/message"
LOG_FILE = "messages.jsonl"

BUTTONS = {"u": "up", "d": "down", "l": "left", "r": "right", "a": "a", "b": "b", "c": "c", "e": "e"}
TYPES = {"d": "digital", "a": "analog"}

recent = deque(maxlen=50)
buttons = {}  # mac -> {button name: last v}
lock = threading.Lock()


def parse_button(msg):
    """Returns (mac, button name, value, type name) for a valid button payload, else None."""
    b, v, m, t = msg.get("b"), msg.get("v"), msg.get("m"), msg.get("t")
    if b not in BUTTONS or t not in TYPES or not isinstance(m, str):
        return None
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        return None
    if t == "d" and v not in (0, 1):
        return None
    return m, BUTTONS[b], v, TYPES[t]


class Handler(BaseHTTPRequestHandler):
    def reply(self, code, body=b"", ctype="text/plain"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        if self.path != PATH:
            return self.reply(404, b"not found")
        try:
            length = int(self.headers.get("Content-Length", 0))
            raw = self.rfile.read(length)
            msg = json.loads(raw)
        except (ValueError, json.JSONDecodeError):
            return self.reply(400, b"bad json")
        if not isinstance(msg, dict):
            return self.reply(400, b"need a JSON object")

        entry = {"time": datetime.now().isoformat(timespec="milliseconds"), "from": self.client_address[0], "msg": msg}
        button = parse_button(msg)
        with lock:
            recent.appendleft(entry)
            if button:
                mac, name, value, _ = button
                buttons.setdefault(mac, {})[name] = value
            with open(LOG_FILE, "a", encoding="utf-8") as f:
                f.write(json.dumps(entry) + "\n")
        # Body exactly as the controller sent it, then the decoded button event if it is one.
        line = f"{entry['time']} {entry['from']:>15}  {raw.decode('utf-8', 'replace')}"
        if button:
            mac, name, value, kind = button
            line += f"  -> {mac} {name}={value} ({kind})"
        print(line)
        self.reply(200, b'{"ok":true}', "application/json")

    def do_GET(self):
        if self.path == PATH:
            self.send_response(405)
            self.send_header("Allow", "POST")
            body = b"this endpoint only accepts POST (JSON); open / to see received messages"
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            return self.wfile.write(body)
        if self.path != "/":
            return self.reply(404, b"not found")
        with lock:
            body = json.dumps({"buttons": buttons, "recent": list(recent)}, indent=2).encode()
        self.reply(200, body, "application/json")

    def log_message(self, fmt, *args):
        pass  # print only accepted messages, not every request line


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--cert", help="PEM certificate chain (enables HTTPS)")
    ap.add_argument("--key", help="PEM private key")
    args = ap.parse_args()
    if args.cert or args.key:
        if not (args.cert and args.key):
            ap.error("--cert and --key must be given together")
        for path in (args.cert, args.key):
            if not os.path.isfile(path):
                ap.error(f"file not found: {os.path.abspath(path)}")

    try:
        srv = ThreadingHTTPServer((args.host, args.port), Handler)
    except OSError as e:  # Linux: EADDRINUSE; Windows reports a busy port as WinError 10013
        ap.error(f"cannot listen on port {args.port} ({e.strerror}); stop the process using it or pick another with --port")
    scheme = "http"
    if args.cert:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2  # controller speaks TLS 1.2 only
        ctx.load_cert_chain(args.cert, args.key)
        srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
        scheme = "https"
    print(f"listening on {scheme}://{args.host}:{args.port}{PATH}")
    srv.serve_forever()


if __name__ == "__main__":
    main()
