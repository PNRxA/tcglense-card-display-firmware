"""What the card-display device API answers, as a table of requests.

test_tools.py runs it against mock_server.py and live_e2e.py against the real
TCGLense API, so the mock the firmware is tested with can't drift from the
server it stands in for. Not run on its own.
"""
import http.client
import json
import time
from urllib.parse import urlparse

BASE = "/api/card-displays/device"
PANEL = "/state?width=800&height=480&bits=1&rotation=270"
SIZE = 48000


def check(url, approve, send):
    """approve(user_code) and send(card or None) act as the signed-in user;
    send(1) must be a card with a picture. Raises AssertionError listing every
    answer that differs; returns how many were checked."""
    host, wrong, seen = urlparse(url).netloc, [], [0]

    def call(method, path, body=None, token=None, ctype="application/json"):
        while True:
            c = http.client.HTTPConnection(host, timeout=60)
            headers = {"Authorization": "Bearer " + token} if token else {}
            data = body if body is None or isinstance(body, str) else json.dumps(body)
            if data is not None and ctype:
                headers["Content-Type"] = ctype
            try:
                c.request(method, BASE + path, data, headers)
                r = c.getresponse()
                raw = r.read()
            except http.client.HTTPException as e:
                return repr(e), {}, b""
            finally:
                c.close()
            if r.status != 429:
                return r.status, r.headers, raw
            time.sleep(int(r.headers["Retry-After"]))

    def expect(status, method, path, body=None, token=None, fields=None, headers=(), size=None, **kw):
        got, head, raw = call(method, path, body, token, **kw)
        want, have = [status], [got]
        if fields is None and isinstance(status, int) and status >= 400 and status != 405:
            fields = {"error"}
        if fields is not None:
            want.append(sorted(fields))
            have.append(sorted(json.loads(raw)) if raw[:1] == b"{" else raw[:40])
        if size is not None:
            want += [size, str(size), "application/octet-stream"]
            have += [len(raw), head.get("Content-Length"), head.get("Content-Type")]
        for k, v in {"Cache-Control": "no-store", **dict(headers)}.items():
            want.append(v)
            have.append(head.get(k) if head else None)
        seen[0] += 1
        if want != have:
            wrong.append(f"{method} {path[:90]} {str(body)[:60]}: expected {want}, got {have}")
        return json.loads(raw) if raw[:1] == b"{" else raw

    # 1. /pair
    pair_fields = {"device_secret", "user_code", "verification_url", "expires_in", "interval"}
    expect(200, "POST", "/pair", {}, fields=pair_fields)
    expect(422, "POST", "/pair", {"model": "x" * 41})
    expect(422, "POST", "/pair", {"model": 5})
    expect(400, "POST", "/pair", "{nope")
    expect(400, "POST", "/pair", {"model": "x" * 5000})  # over 4 KiB
    expect(415, "POST", "/pair", {}, ctype=None)
    expect(405, "GET", "/pair")

    # 2. /token
    who = {"model": "xteink-x4-pro", "firmware": "0.1.0"}
    older = expect(200, "POST", "/pair", who, fields=pair_fields)
    pairing = expect(200, "POST", "/pair", who, fields=pair_fields)
    secret = {"device_secret": pairing["device_secret"]}
    expect(401, "POST", "/token", {"device_secret": "ab" * 32})
    expect(422, "POST", "/token", {})
    expect(200, "POST", "/token", secret, fields={"status"})
    expect(200, "POST", "/token", {"device_secret": older["device_secret"]}, fields={"status"})
    approve(pairing["user_code"])
    token = expect(200, "POST", "/token", secret, fields={"status", "token", "device_id", "name"})["token"]
    expect(401, "POST", "/token", secret)

    # 3. /state
    state_fields = {"version", "frame", "next_check_seconds"}

    def state(query="", want=200, path=PANEL):
        return expect(want, "GET", path + query, token=token, fields=state_fields if want == 200 else None)

    def takes(query):
        t0 = time.monotonic()
        s = state(query)
        return s["version"], round(time.monotonic() - t0)

    def true(what, ok):
        seen[0] += 1
        if not ok:
            wrong.append(what)

    expect(401, "GET", PANEL)
    expect(401, "GET", "/state", token="tcge_" + "0" * 64)
    for q in ("", "?width=800&height=480", "?width=800&height=480&bits=3", "?width=63&height=480&bits=1",
              "?width=1600&height=1600&bits=1", "?width=a&height=480&bits=1", "?width=800&height=480&bits=1&rotation=45",
              "?width=800&height=480&bits=1&rotation=360", "?width=800&height=480&bits=1&rotation=-90"):
        state(q, 422, "/state")
    for q in ("&wait=x", "&wait=-1", "&wait=1.5", "&wait="):
        state(q, 400)
    for q in ("&battery=200", "&battery=x", "&wait=99", "&more=1"):
        state(q)
    idle = state()
    true("no card: frame is null", idle["frame"] is None)
    v = idle["version"]
    true("wait is held while `have` is current", takes("&wait=1&have=" + v) == (v, 1))
    true("a stale `have` answers at once", takes("&wait=3&have=other") == (v, 0))
    true("no `have` answers at once", takes("&wait=3") == (v, 0))

    # 4. /raster
    expect(404, "GET", f"/frames/{v}/raster", token=token)
    send(1)
    card = state()
    true("frame", card["frame"] == {"width": 800, "height": 480, "bits": 1, "size": SIZE})
    raster = f"/frames/{card['version']}/raster"
    for q, n in (("", SIZE), ("?offset=0", 16384), ("?limit=4096", 4096), ("?offset=47000", 1000),
                 ("?offset=47999&limit=5", 1), ("?offset=0&limit=99999", 16384)):
        expect(200, "GET", raster + q, token=token, size=n)
    whole = b"".join(call("GET", f"{raster}?offset={o}&limit=4096", token=token)[2] for o in range(0, SIZE, 4096))
    true("the chunks add up to the whole", whole == call("GET", raster, token=token)[2])
    for q in (f"?offset={SIZE}", "?offset=99999"):
        expect(416, "GET", raster + q, token=token, headers=[("Content-Range", f"bytes */{SIZE}")])
    for q in ("?offset=x", "?offset=-1", "?offset="):
        expect(400, "GET", raster + q, token=token)
    expect(404, "GET", f"/frames/{v}/raster", token=token)
    expect(401, "GET", raster)

    # 5. /ack
    ack = f"/frames/{card['version']}/ack"
    for body in ({"status": "shown"}, {"status": "failed", "detail": "x"}, {"status": "failed", "detail": None},
                 {"status": "failed", "detail": "é" * 200}, {"status": "shown", "more": 1}):
        expect(204, "POST", ack, body, token, headers=[("Content-Type", None)])
    expect(204, "POST", f"/frames/{v}/ack", {"status": "shown"}, token)
    for body in ({}, {"status": "ok"}, {"status": "failed", "detail": "x" * 201}, {"status": "failed", "detail": 5}):
        expect(422, "POST", ack, body, token)
    expect(400, "POST", ack, "{", token)
    expect(415, "POST", ack, {"status": "shown"}, token, ctype=None)
    expect(401, "POST", ack, {"status": "shown"})

    # what makes a new version
    send(1)
    again = state()["version"]
    true("the same card again is a new version", again != card["version"])
    true("another panel is a new version", state(path=PANEL.replace("270", "90"))["version"] != again)
    true("the first panel back is the old version", state()["version"] == again)
    send(None)
    empty = state()["version"]
    true("clearing is a new version", empty not in (again, v))
    send(None)
    true("clearing twice changes nothing", state()["version"] == empty)

    assert not wrong, "\n".join(["the device API answered differently:"] + wrong)
    return seen[0]
