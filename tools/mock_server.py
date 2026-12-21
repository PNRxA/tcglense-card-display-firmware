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

A failure from /mock/fail carries Retry-After only when it is a 429, like the
real server's. tools/contract.py checks that this mock answers as that server
does (`tools/live_e2e.py` runs the same table against the real one).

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


class Refuse(Exception):
    """An error answer: status, message."""


def whole_number(q, name, default):
    """A query parameter the server reads as an unsigned integer."""
    v = q.get(name, default)
    if not str(v).isdecimal():
        raise Refuse(400, "invalid query parameters")
    return int(v)


def text(body, name, limit):
    """An optional string field: 422 for another type or too many characters."""
    v = body.get(name)
    if v is not None and (not isinstance(v, str) or len(v) > limit):
        raise Refuse(422, f"bad {name}")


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
        self.pairings = []  # oldest first; several may be open
        self.token = None
        self.card = None
        self.rev = 0
        self.panel = None
        self.acks, self.log, self.fails = [], [], {}
        self.cache = {}

    def version(self):
        return hashlib.sha256(repr((self.token, self.rev, self.card, self.panel)).encode()).hexdigest()[:16]

    def approve(self):
        if self.pairings:
            self.pairings[-1]["approved"] = True


def make_handler(st):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *a):
            pass

        def reply(self, status, body=None, raw=None, headers=()):
            data = raw if raw is not None else b"" if body is None else json.dumps(body).encode()
            self.send_response(status)
            if raw is not None or body is not None:
                self.send_header("Content-Type", "application/octet-stream" if raw is not None else "application/json")
            if status != 204:
                self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            for k, v in headers:
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(data)

        def json_body(self):
            """The body's object. Called by a route after its bearer check, as
            the server does: 415, 400, then 422."""
            if self.headers.get("Content-Type", "").split(";")[0] != "application/json":
                raise Refuse(415, "Content-Type must be application/json")
            try:
                body = json.loads(self.raw if len(self.raw) <= 4096 else "")
            except ValueError:
                raise Refuse(400, "request body is not valid JSON")
            if not isinstance(body, dict):
                raise Refuse(422, "request body does not match the expected schema")
            return body

        def do_GET(self):
            self.answer("GET")

        def do_POST(self):
            self.answer("POST")

        def answer(self, method):
            self.raw = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            try:
                self.route(method)
            except Refuse as e:
                self.reply(e.args[0], {"error": e.args[1]})

        def route(self, method):
            u = urlparse(self.path)
            q = {k: v[0] for k, v in parse_qs(u.query, keep_blank_values=True).items()}
            with st.cv:
                if u.path.startswith("/mock/"):
                    return self.mock(u.path[6:], json.loads(self.raw or b"{}"))
                p = u.path[len(BASE):] if u.path.startswith(BASE) else ""
                part = p.split("/")
                name = part[-1]
                framed = len(part) == 4 and part[1] == "frames"
                want = {"/pair": "POST", "/token": "POST", "/state": "GET"}.get(p) or (
                    {"raster": "GET", "ack": "POST"}.get(name) if framed else None)
                if want is None:
                    return self.reply(404)
                if method != want:
                    return self.reply(405, headers=[("Allow", want)])
                st.log.append({"method": method, "path": p, "query": u.query, "body": self.raw.decode("utf-8", "replace")})
                f = st.fails.get(name)
                if f and f["after"] > 0:
                    f["after"] -= 1
                elif f and f["count"] > 0:
                    f["count"] -= 1
                    return self.reply(f["status"], {"error": "mock failure"},
                                      headers=[("Retry-After", "1")] if f["status"] == 429 else [])
                if p == "/pair":
                    return self.pair(self.json_body())
                if p == "/token":
                    return self.token(self.json_body())
                if st.token is None or self.headers.get("Authorization") != "Bearer " + st.token:
                    raise Refuse(401, "invalid or revoked device token")
                if p == "/state":
                    return self.state(q)
                if name == "raster":
                    return self.raster(part[2], q)
                return self.ack(part[2], self.json_body())

        def ack(self, version, body):
            if body.get("status") not in ("shown", "failed"):
                raise Refuse(422, "request body does not match the expected schema")
            text(body, "detail", 200)
            st.acks.append({"version": version, **body, "current": version == st.version()})
            self.reply(204)

        def pair(self, body):
            text(body, "model", 40)
            text(body, "firmware", 40)
            code = "".join(secrets.choice(ALPHABET) for _ in range(8))
            code = code[:4] + "-" + code[4:]
            st.pairings.append({"secret": secrets.token_hex(32), "approved": False})
            if st.args.auto_approve is not None:
                threading.Timer(st.args.auto_approve, st.approve).start()
            self.reply(200, {"device_secret": st.pairings[-1]["secret"], "user_code": code,
                             "verification_url": f"{st.args.public_url}/card-displays/pair?code={code}",
                             "expires_in": 600, "interval": st.args.interval})

        def token(self, body):
            if not isinstance(body.get("device_secret"), str):
                raise Refuse(422, "request body does not match the expected schema")
            pairing = next((p for p in st.pairings if p["secret"] == body["device_secret"]), None)
            if pairing is None:
                raise Refuse(401, "unknown pairing")
            if not pairing["approved"]:
                return self.reply(200, {"status": "pending"})
            st.pairings.remove(pairing)
            st.token = "tcge_" + secrets.token_hex(32)
            self.reply(200, {"status": "approved", "token": st.token, "device_id": 12, "name": "Desk display"})

        def state(self, q):
            wait = whole_number(q, "wait", 0)
            try:
                panel = tuple(int(q[k]) for k in ("width", "height", "bits")) + (int(q.get("rotation", 0)),)
            except (KeyError, ValueError):
                raise Refuse(422, "bad panel")
            w, h, bits, rot = panel
            if not (64 <= w <= 1600 and 64 <= h <= 1600 and w * h <= 1000000 and bits in (1, 2) and rot in (0, 90, 180, 270)):
                raise Refuse(422, "bad panel")
            st.panel = panel
            end = time.monotonic() + min(25, wait)
            token = st.token
            while q.get("have") == st.version() and time.monotonic() < end:
                st.cv.wait(end - time.monotonic())
            if st.token != token:
                raise Refuse(401, "invalid or revoked device token")
            frame = None if st.card is None else {
                "width": w, "height": h, "bits": bits, "size": (w * bits + 7) // 8 * h}
            self.reply(200, {"version": st.version(), "frame": frame, "next_check_seconds": 900})

        def raster(self, version, q):
            off, lim = whole_number(q, "offset", 0), min(16384, whole_number(q, "limit", 16384))
            if version != st.version() or st.card is None:
                raise Refuse(404, "frame not found")
            key = (st.card, st.panel)
            data = st.cache.setdefault(key, None) or raster(st.card, *st.panel)
            st.cache[key] = data
            if "offset" in q or "limit" in q:
                if off >= len(data):
                    return self.reply(416, {"error": "past the end"}, headers=[("Content-Range", f"bytes */{len(data)}")])
                data = data[off:off + lim]
            self.reply(200, raw=data)

        def mock(self, what, body):
            if what == "approve":
                st.approve()
            elif what == "card" and body.get("id") is None and st.card is None:
                pass  # clearing an empty display changes nothing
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
