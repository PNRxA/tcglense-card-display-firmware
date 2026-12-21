#!/usr/bin/env python3
"""cardsim (lib/tcge_core on this PC) against a REAL TCGLense API.

    python3 tools/live_e2e.py --server http://127.0.0.1:18080 --db /tmp/cards.db \\
        --email e2e@tcglense.test --password password123

The API must run with CARD_DISPLAYS_ENABLED=true and SEED_DUMMY_DATA=true, on a
THROWAWAY SQLite database: the seeded cards have no pictures, so this script
writes Scryfall image URLs into some of their rows (--db). The server then
fetches those pictures, so it needs the internet.

This script plays the signed-in user (pair, send, clear, unpair); cardsim plays
the display. After every step it checks the server's own view, and the PNG of
the glass is compared pixel by pixel with GET .../preview turned upright.
tools/contract.py then checks the raw answers, the same table the mock server
is held to. Stdlib only, takes about a minute (the server allows 10 pairings a
minute). Exit 0 = every step passed. --keep DIR keeps the PNGs.
"""
import argparse
import base64
import json
import os
import re
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import contract  # noqa: E402

SIM = os.path.join(ROOT, ".pio", "sim", "cardsim")
ART = {  # seeded card -> a Scryfall image
    "dummy-dmb-0001": "7/6/7673784e-db4b-43a1-8d55-1bb9fc1e284f",  # Lightning Bolt
    "dummy-dmb-0002": "8/e/8ee443cc-e17a-493b-9c93-1f9e141a30e4",  # Sol Ring
    "dummy-dmb-0003": "6/9/6904ea20-e504-47da-95a0-08739fdde260",  # Delver of Secrets
    "dummy-dmb-0004": "0/0/00000000-0000-0000-0000-000000000000",  # no such image: 503
}
BOLT, RING, DELVER, BROKEN, NO_ART = [f"dummy-dmb-{i:04}" for i in range(1, 6)]
X4 = "800x480x1x270"
GREY = {0xFF: 0, 0xAD: 1, 0x52: 2, 0x00: 3}  # cardsim's red channel -> darkness


class Api:
    def __init__(self, base):
        self.base, self.token = base.rstrip("/"), None
        self.opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def call(self, method, path, body=None, expect=200):
        req = urllib.request.Request(self.base + path, None if body is None else json.dumps(body).encode(),
                                     {"Content-Type": "application/json"}, method=method)
        if self.token:
            req.add_header("Authorization", "Bearer " + self.token)
        try:
            with self.opener.open(req, timeout=60) as r:
                status, raw = r.status, r.read()
        except urllib.error.HTTPError as e:
            status, raw = e.code, e.read()
        assert status == expect, f"{method} {path} -> {status} (expected {expect}): {raw[:300]!r}"
        return json.loads(raw) if raw else None


def glass_levels(path):
    """(width, height, rows of darkness 0..3) of a PNG written by cardsim."""
    data, pos, idat = open(path, "rb").read(), 8, b""
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        if kind == b"IHDR":
            w, h = struct.unpack(">II", data[pos + 8:pos + 16])
        if kind == b"IDAT":
            idat += data[pos + 8:pos + 8 + n]
        pos += 12 + n
    raw, row = zlib.decompress(idat), 1 + 3 * w
    return w, h, [[GREY[raw[y * row + 1 + 3 * x]] for x in range(w)] for y in range(h)]


def preview_levels(p):
    """A CardDisplayPreview the way the contract says to draw it: turned
    counter-clockwise by `rotation`. Written apart from cardsim's own turn."""
    raw, bits = base64.b64decode(p["raster"]), p["bits"]
    n = (p["width"] * bits + 7) // 8
    assert len(raw) == n * p["height"], "raster size"
    top = 3 if bits == 1 else 1
    rows = [[((raw[y * n + x * bits // 8] >> (8 - bits - x * bits % 8)) & ((1 << bits) - 1)) * top
             for x in range(p["width"])] for y in range(p["height"])]
    for _ in range(p["rotation"] // 90):
        rows = [list(r) for r in zip(*rows)][::-1]  # one quarter turn counter-clockwise
    assert (p["upright_width"], p["upright_height"]) == (len(rows[0]), len(rows)), "upright size"
    return len(rows[0]), len(rows), rows


class Display:
    """One simulated display: a state file, a PNG and a model."""

    def __init__(self, server, folder, name, model, panel):
        self.server, self.name, self.model, self.panel = server, name, model, panel
        self.state, self.glass, self.id = f"{folder}/{name}.state", f"{folder}/{name}.png", None

    def start(self, wake, awake_ms=1500, battery=87):
        return subprocess.Popen(
            [SIM, "--server", self.server, "--state", self.state, "--glass", self.glass, "--wake", wake, "--model",
             self.model, "--panel", self.panel, "--awake-ms", str(awake_ms), "--battery", str(battery)],
            stdout=subprocess.PIPE, text=True)

    def wake(self, wake="timer", **k):
        p = self.start(wake, **k)
        out, _ = p.communicate(timeout=180)
        assert p.returncode == 0, out
        return out


def until(p, prefix):
    seen = []
    for line in p.stdout:
        seen.append(line)
        if line.startswith(prefix):
            return line.strip()
    raise AssertionError(f"no {prefix!r} in: {''.join(seen)}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--server", required=True)
    ap.add_argument("--db", required=True, help="the API's throwaway SQLite file")
    ap.add_argument("--email", default="e2e@tcglense.test")
    ap.add_argument("--password", default="password123")
    ap.add_argument("--keep", help="copy the PNGs here")
    args = ap.parse_args()

    subprocess.run([os.path.join(ROOT, "tools", "build_sim.sh")], check=True, stdout=subprocess.DEVNULL)
    api = Api(args.server)
    if not api.call("GET", "/api/config").get("card_displays_enabled"):
        sys.exit("card_displays_enabled is false: start the API with CARD_DISPLAYS_ENABLED=true")
    if not os.path.isfile(args.db):
        sys.exit(f"{args.db} does not exist")
    with sqlite3.connect(args.db, timeout=30) as db:
        if db.execute("select count(*) from cards where external_id not like 'dummy-%'").fetchone()[0]:
            sys.exit("--db holds real cards: this script only writes to a seeded throwaway database")
        for card, art in ART.items():
            db.execute("update cards set image_normal=?, image_large=? where external_id=?",
                       (f"https://cards.scryfall.io/normal/front/{art}.jpg?1",
                        f"https://cards.scryfall.io/large/front/{art}.jpg?1", card))
    db.close()
    api.token = api.call("POST", "/api/auth/login", {"email": args.email, "password": args.password})["access_token"]

    folder = tempfile.mkdtemp(prefix="cardsim-live-")
    base = "/api/card-displays"
    x4 = Display(args.server, folder, "x4pro", "xteink-x4-pro", X4)
    steps, paired = [], []

    def step(fn):
        steps.append(fn)
        return fn

    def info(d):
        return next(i for i in api.call("GET", base)["displays"] if i["id"] == d.id)

    def send(d, card, expect=200):
        return api.call("PUT", f"{base}/{d.id}/card", {"game": "mtg", "card_id": card}, expect)

    def on_screen(d):
        i = info(d)
        assert i["current"] and i["shown"], i
        assert (i["shown"]["version"], i["shown"]["status"]) == (i["current"]["version"], "shown"), i
        return i

    def same_picture(d):
        w, h, seen = glass_levels(d.glass)
        pw, ph, want = preview_levels(api.call("GET", f"{base}/{d.id}/preview"))
        assert (w, h) == (pw, ph), (w, h, pw, ph)
        wrong = sum(a != b for r, s in zip(seen, want) for a, b in zip(r, s))
        assert wrong == 0, f"{wrong} of {w * h} pixels differ from the server's preview"
        dark = sum(v > 0 for r in seen for v in r) / (w * h)
        assert 0.1 < dark < 0.95, f"{dark:.0%} dark: not a card"
        return f"{w}x{h} glass == preview, {dark:.0%} dark"

    def keep(d, name):
        shutil.copy(d.glass, f"{folder}/{name}.png")

    def pair(d):
        while True:
            p = d.start("cold", awake_ms=2000)
            line = until(p, ("PAIR ", "FAIL pair http=429"))
            if line.startswith("PAIR "):
                break
            p.communicate()  # 10 pairings a minute per IP: wait for the next
            time.sleep(6)
        code, url = re.fullmatch(r"PAIR code=(\S+) url=(\S+)", line).groups()
        assert url.endswith("/card-displays/pair?code=" + code), line
        typed = {"code": code.lower().replace("-", " ")}
        assert api.call("POST", f"{base}/pairing/preview", typed)["model"] == d.model
        got = api.call("POST", f"{base}/pairing/approve", {**typed, "name": d.name}, 201)
        d.id = got["id"]
        paired.append(d.id)
        assert got["panel"] is None and got["current"] is None and got["shown"] is None, got
        out, _ = p.communicate(timeout=60)
        assert f"APPROVED device_id={d.id}" in out and "DRAW 2" in out and out.endswith("SLEEP seconds=900\n"), out
        return code

    @step
    def pair_and_idle():
        """pair: code shown, approved, token collected; idle screen drawn and acked"""
        code = pair(x4)
        i = info(x4)
        assert i["panel"] == {"width": 800, "height": 480, "bits": 1, "rotation": 270}, i
        assert i["battery_percent"] == 87 and i["current"] is None and i["shown"]["status"] == "shown", i
        api.call("POST", f"{base}/pairing/preview", {"code": code}, 404)
        return f"device {x4.id}, code spent"

    @step
    def no_image():
        """a card without a picture is refused at send"""
        assert send(x4, NO_ART, 422)["code"] == "no_image"

    @step
    def timed_wake():
        """send: the next timed wake fetches 12 chunks, draws, acks"""
        send(x4, BOLT)
        out = x4.wake()
        assert out.count("/raster?") == 12 and "DRAW card" in out and "/ack -> 204" in out, out
        on_screen(x4)
        keep(x4, "card")
        return same_picture(x4)

    @step
    def nothing_new():
        """nothing new: a timed wake is one request"""
        out = x4.wake()
        assert out.count("HTTP ") == 1 and "DRAW" not in out, out

    @step
    def latest_wins():
        """two cards sent while asleep: only the second is drawn"""
        send(x4, DELVER)
        send(x4, RING)
        assert x4.wake().count("DRAW card") == 1
        assert on_screen(x4)["current"]["card_id"] == RING
        return same_picture(x4)

    @step
    def superseded():
        """a card sent during the download: 404 between chunks, then the new one"""
        send(x4, DELVER)
        p = x4.start("timer")
        until(p, "FETCH")
        send(x4, BOLT)
        out, _ = p.communicate(timeout=60)
        assert "FRAME superseded" in out and out.count("DRAW card") == 1 and out.endswith("SLEEP seconds=900\n"), out
        assert on_screen(x4)["current"]["card_id"] == BOLT
        return same_picture(x4)

    @step
    def long_poll():
        """button wake: a card sent from the phone arrives through the long poll"""
        p = x4.start("button", awake_ms=6000)
        time.sleep(1.5)
        t0 = time.monotonic()
        send(x4, RING)
        until(p, "SHOWN")
        took = time.monotonic() - t0
        assert took < 3, took
        assert "/ack -> 204" in p.communicate(timeout=60)[0]
        on_screen(x4)
        return f"on the glass after {took:.2f}s"

    @step
    def art_missing():
        """503: the picture can't be had; the old card stays, nothing is reported failed"""
        before = open(x4.glass, "rb").read()
        send(x4, BROKEN)
        out = x4.wake()
        assert "-> 503" in out and "DRAW" not in out and "/ack" not in out, out
        assert open(x4.glass, "rb").read() == before
        i = info(x4)
        assert i["shown"]["version"] != i["current"]["version"] and i["shown"]["status"] == "shown", i

    @step
    def clear():
        """clear: the idle screen, acked; clearing again changes nothing"""
        api.call("DELETE", f"{base}/{x4.id}/card")
        out = x4.wake()
        assert "DRAW 2" in out and "/ack -> 204" in out, out
        api.call("DELETE", f"{base}/{x4.id}/card")
        assert x4.wake().count("HTTP ") == 1

    @step
    def other_models():
        """every model's panel report, the turned-over mount and 2-bit grey"""
        did = []
        for name, model, panel in [("x4", "xteink-x4", X4), ("x3", "xteink-x3", "792x528x1x270"),
                                   ("x4classic", "xteink-x4-classic", X4),
                                   ("x4pro-gray", "xteink-x4-pro", "800x480x2x270"),
                                   ("x4-turned", "xteink-x4", "800x480x1x90")]:
            d = Display(args.server, folder, name, model, panel)
            pair(d)
            assert info(d)["model"] == model
            send(d, BOLT)
            out = d.wake()
            assert "DRAW card" in out, out
            on_screen(d)
            did.append(f"{name}: {same_picture(d)}, {out.count('/raster?')} chunks")
        return "; ".join(did)

    @step
    def raw_answers():
        """tools/contract.py: statuses, fields and headers, the bad requests too"""
        ids = []

        def approve(code):
            ids.append(api.call("POST", f"{base}/pairing/approve", {"code": code, "name": "Contract"}, 201)["id"])
            paired.append(ids[0])

        def card(c):
            if c is None:
                api.call("DELETE", f"{base}/{ids[0]}/card")
            else:
                api.call("PUT", f"{base}/{ids[0]}/card", {"game": "mtg", "card_id": BOLT})

        return f"{contract.check(args.server, approve, card)} checks"

    @step
    def unpair_while_waiting():
        """unpair during a long poll: 401, and a new code since someone is there"""
        d = Display(args.server, folder, "gone", "xteink-x3", "792x528x1x270")
        pair(d)
        p = d.start("button", awake_ms=8000)
        time.sleep(1.5)
        t0 = time.monotonic()
        api.call("DELETE", f"{base}/{d.id}", expect=204)
        paired.remove(d.id)
        until(p, "UNPAIRED")
        took = time.monotonic() - t0
        until(p, "PAIR ")
        p.terminate()
        p.communicate()
        assert took < 3, took
        return f"after {took:.2f}s"

    @step
    def unpair():
        """unpair while asleep: 401 on the next wake, token wiped, "not paired", no timer"""
        api.call("DELETE", f"{base}/{x4.id}", expect=204)
        paired.remove(x4.id)
        out = x4.wake()
        assert "-> 401" in out and "UNPAIRED" in out and "DRAW 6" in out and out.endswith("SLEEP seconds=0\n"), out
        assert "tcge_" not in open(x4.state).read()

    passed = 0
    for fn in steps:
        try:
            detail = fn()
        except Exception as e:  # noqa: BLE001
            print(f"FAIL  {fn.__doc__}: {type(e).__name__}: {e}", flush=True)
            break
        passed += 1
        print(f"PASS  {fn.__doc__}" + (f"  [{detail}]" if detail else ""), flush=True)
    for i in paired:  # an account holds 12 displays: leave none behind
        api.call("DELETE", f"{base}/{i}", expect=204)
    if args.keep:
        os.makedirs(args.keep, exist_ok=True)
        for f in os.listdir(folder):
            if f.endswith(".png"):
                shutil.copy(f"{folder}/{f}", args.keep)
    shutil.rmtree(folder)
    print(f"{passed}/{len(steps)} steps passed")
    return 0 if passed == len(steps) else 1


if __name__ == "__main__":
    sys.exit(main())
