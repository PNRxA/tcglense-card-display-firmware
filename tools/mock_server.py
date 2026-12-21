#!/usr/bin/env python3
"""A stand-in for TCGLense's card-display device API (stdlib only).

    python3 tools/mock_server.py --port 18090 --auto-approve 3

Implements /api/card-displays/device/* as the protocol describes, plus /mock/*
standing in for the signed-in user and for trouble on the wire (POST, JSON):
    /mock/approve {}            approve the open pairing
    /mock/card {"id": 7}        send a "card" (a test pattern); {"id": null} clears it
    /mock/revoke {}             unpair every display
    /mock/fail {"route": "raster", "status": 503, "count": 2, "after": 0}
    /mock/log {}                every device request so far

To point real hardware at it: --host 0.0.0.0 --public-url http://<pc-ip>:18090
"""
import argparse
import hashlib
import json
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

BASE = "/api/card-displays/device"
ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"


def pixel(card, x, y, w, h):
    """Darkness 0..3 of the upright test pattern: a frame, a corner block at the
    top left (so orientation is visible) and four grey bands."""
    if x < 6 or y < 6 or x >= w - 6 or y >= h - 6:
        return 3
    if x < 80 and y < 80:
        return 3
    if y > h // 2:
        return min(3, (x * 4) // w)
    return 3 if ((x + y * card) // 24) % 2 else 0


def raster(card, w, h, bits, rot):
    uw, uh = (h, w) if rot in (90, 270) else (w, h)
    out = bytearray()
    for ny in range(h):
        row = 0
        for nx in range(w):  # native -> upright: undo a clockwise turn
            x, y = {0: (nx, ny), 90: (ny, w - 1 - nx), 180: (w - 1 - nx, h - 1 - ny), 270: (h - 1 - ny, nx)}[rot]
            d = pixel(card, x, y, uw, uh)
            if bits == 1:  # an ordered 2x2 dither
                d = 1 if d * 4 > [1, 9, 7, 3][(y % 2) * 2 + x % 2] else 0
            row = (row << bits) | d
        n = (w * bits + 7) // 8
        out += (row << (n * 8 - w * bits)).to_bytes(n, "big")
    return bytes(out)


class State:
    def __init__(self, args):
        self.args = args
        self.cv = threading.Condition()
        self.pairing = None
        self.token = None
        self.card = None
        self.rev = 0
        self.panel = None
        self.acks, self.log, self.fails = [], [], {}
        self.cache = {}

    def version(self):
        return hashlib.sha256(repr((self.token, self.rev, self.card, self.panel)).encode()).hexdigest()[:16]

    def approve(self):
        if self.pairing:
            self.pairing["approved"] = True


def make_handler(st):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *a):
            pass

        def reply(self, status, body=None, raw=None, headers=()):
            data = raw if raw is not None else b"" if body is None else json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/octet-stream" if raw is not None else "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            for k, v in headers:
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(data)

        def json_body(self):
            n = int(self.headers.get("Content-Length") or 0)
            return json.loads(self.rfile.read(n) or b"{}")

        def do_GET(self):
            self.route("GET", {})

        def do_POST(self):
            self.route("POST", self.json_body())

        def route(self, method, body):
            u = urlparse(self.path)
            q = {k: v[0] for k, v in parse_qs(u.query).items()}
            with st.cv:
                if u.path.startswith("/mock/"):
                    return self.mock(u.path[6:], body)
                if not u.path.startswith(BASE):
                    return self.reply(404, {"error": "not found"})
                p = u.path[len(BASE):]
                name = p.rsplit("/", 1)[-1]
                st.log.append({"method": method, "path": p, "query": u.query, "body": body})
                f = st.fails.get(name)
                if f and f["after"] > 0:
                    f["after"] -= 1
                elif f and f["count"] > 0:
                    f["count"] -= 1
                    return self.reply(f["status"], {"error": "mock failure"}, headers=[("Retry-After", "1")])
                if p == "/pair":
                    return self.pair(body)
                if p == "/token":
                    return self.token(body)
                if st.token is None or self.headers.get("Authorization") != "Bearer " + st.token:
                    return self.reply(401, {"error": "unauthorized"})
                if p == "/state":
                    return self.state(q)
                part = p.split("/")
                if len(part) == 4 and part[1] == "frames" and part[3] == "raster":
                    return self.raster(part[2], q)
                if len(part) == 4 and part[1] == "frames" and part[3] == "ack":
                    if body.get("status") not in ("shown", "failed") or len(body.get("detail") or "") > 200:
                        return self.reply(422, {"error": "bad ack"})
                    st.acks.append({"version": part[2], **body, "current": part[2] == st.version()})
                    return self.reply(204)
                return self.reply(404, {"error": "not found"})

        def pair(self, body):
            code = "".join(secrets.choice(ALPHABET) for _ in range(8))
            code = code[:4] + "-" + code[4:]
            st.pairing = {"secret": secrets.token_hex(32), "approved": False}
            if st.args.auto_approve is not None:
                threading.Timer(st.args.auto_approve, st.approve).start()
            self.reply(200, {"device_secret": st.pairing["secret"], "user_code": code,
                             "verification_url": f"{st.args.public_url}/card-displays/pair?code={code}",
                             "expires_in": 600, "interval": st.args.interval})

        def token(self, body):
            if not st.pairing or body.get("device_secret") != st.pairing["secret"]:
                return self.reply(401, {"error": "unknown pairing"})
            if not st.pairing["approved"]:
                return self.reply(200, {"status": "pending"})
            st.pairing, st.token = None, "tcge_" + secrets.token_hex(32)
            self.reply(200, {"status": "approved", "token": st.token, "device_id": 12, "name": "Desk display"})

        def state(self, q):
            try:
                panel = tuple(int(q[k]) for k in ("width", "height", "bits")) + (int(q.get("rotation", 0)),)
            except (KeyError, ValueError):
                return self.reply(422, {"error": "bad panel"})
            w, h, bits, rot = panel
            if not (64 <= w <= 1600 and 64 <= h <= 1600 and w * h <= 1000000 and bits in (1, 2) and rot % 90 == 0):
                return self.reply(422, {"error": "bad panel"})
            st.panel = panel
            end = time.monotonic() + min(25, max(0, int(q.get("wait", 0))))
            token = st.token
            while q.get("have") == st.version() and time.monotonic() < end:
                st.cv.wait(end - time.monotonic())
            if st.token != token:
                return self.reply(401, {"error": "unauthorized"})
            frame = None if st.card is None else {
                "width": w, "height": h, "bits": bits, "size": (w * bits + 7) // 8 * h}
            self.reply(200, {"version": st.version(), "frame": frame, "next_check_seconds": 900})

        def raster(self, version, q):
            if version != st.version() or st.card is None:
                return self.reply(404, {"error": "not the current version"})
            key = (st.card, st.panel)
            data = st.cache.setdefault(key, None) or raster(st.card, *st.panel)
            st.cache[key] = data
            if "offset" in q or "limit" in q:
                off, lim = int(q.get("offset", 0)), min(16384, int(q.get("limit", 16384)))
                if off >= len(data):
                    return self.reply(416, {"error": "past the end"}, headers=[("Content-Range", f"bytes */{len(data)}")])
                data = data[off:off + lim]
            self.reply(200, raw=data)

        def mock(self, what, body):
            if what == "approve":
                st.approve()
            elif what == "card":
                st.card, st.rev = body.get("id"), st.rev + 1
            elif what == "revoke":
                st.token = None
            elif what == "fail":
                st.fails[body["route"]] = {"status": body["status"], "count": body.get("count", 1),
                                           "after": body.get("after", 0)}
            elif what != "log":
                return self.reply(404, {"error": "?"})
            st.cv.notify_all()
            self.reply(200, {"requests": st.log, "acks": st.acks, "version": st.version()})

    return H


def serve(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=18090)
    ap.add_argument("--public-url")
    ap.add_argument("--auto-approve", type=float, help="approve each pairing after this many seconds")
    ap.add_argument("--interval", type=int, default=5)
    args = ap.parse_args(argv)
    srv = ThreadingHTTPServer((args.host, args.port), None)
    srv.daemon_threads = True
    args.public_url = args.public_url or f"http://{args.host}:{srv.server_port}"
    srv.RequestHandlerClass = make_handler(State(args))
    return srv, args.public_url


if __name__ == "__main__":
    s, url = serve()
    print("mock server on", url, flush=True)
    s.serve_forever()
