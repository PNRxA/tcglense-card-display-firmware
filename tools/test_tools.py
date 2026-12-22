"""cardsim (the firmware's core on this PC) against the mock server, over HTTP.

    python3 -m unittest tools/test_tools.py -v
"""
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import contract  # noqa: E402
import mock_server  # noqa: E402
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import package_release  # noqa: E402
import release_notice  # noqa: E402

SIM = os.path.join(ROOT, ".pio", "sim", "cardsim")


class EndToEnd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.run([os.path.join(ROOT, "tools", "build_sim.sh")], check=True, stdout=subprocess.DEVNULL)

    def setUp(self):
        self.srv, self.url = mock_server.serve(["--port", "0", "--auto-approve", "0.2", "--interval", "1"])
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.dir = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        self.dir.cleanup()

    def mock(self, what, **body):
        r = urllib.request.Request(f"{self.url}/mock/{what}", json.dumps(body).encode(), method="POST")
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(r) as f:
            return json.load(f)

    def start(self, wake, panel="800x480x1x270", awake=1500):
        return subprocess.Popen(
            [SIM, "--server", self.url, "--state", self.dir.name + "/s", "--glass", self.dir.name + "/g.png",
             "--wake", wake, "--panel", panel, "--awake-ms", str(awake), "--battery", "87"],
            stdout=subprocess.PIPE, text=True)

    def wake(self, *a, **k):
        p = self.start(*a, **k)
        out, _ = p.communicate(timeout=60)
        self.assertEqual(p.returncode, 0, out)
        return out

    def glass(self):
        with open(self.dir.name + "/g.png", "rb") as f:
            return f.read()

    def test_life_of_a_display(self):
        out = self.wake("cold", awake=2500)
        self.assertIn("APPROVED device_id=12", out)
        self.assertTrue(out.endswith("SLEEP seconds=900\n"), out)
        idle = self.glass()
        # A card sent while it sleeps shows up on the next timed wake.
        self.mock("card", id=3)
        out = self.wake("timer")
        self.assertIn("DRAW card", out)
        log = self.mock("log")
        self.assertEqual({k: log["acks"][-1][k] for k in ("status", "current")}, {"status": "shown", "current": True})
        chunks = [r["query"] for r in log["requests"] if r["path"].endswith("/raster")]
        self.assertEqual(len(chunks), 12)
        self.assertEqual(chunks[-1], "offset=45056&limit=2944")
        card = self.glass()
        self.assertNotEqual(idle, card)
        # Nothing new: one request, nothing drawn.
        out = self.wake("timer")
        self.assertEqual(out.count("HTTP "), 1, out)
        self.assertNotIn("DRAW", out)
        self.assertIn("&battery=87", out)
        # 503: the image stays, the wake counts as failed.
        self.mock("card", id=5)
        self.mock("fail", route="raster", status=503, count=9, after=2)
        out = self.wake("timer")
        self.assertNotIn("DRAW", out)
        self.assertEqual(self.glass(), card)
        self.mock("fail", route="raster", status=503, count=0)
        self.assertIn("DRAW card", self.wake("timer"))
        # Cleared, then unpaired.
        self.mock("card", id=None)
        self.assertIn("DRAW 2", self.wake("timer"))
        self.assertEqual(self.glass(), idle)
        self.mock("revoke")
        out = self.wake("timer")
        self.assertIn("UNPAIRED", out)
        self.assertTrue(out.endswith("SLEEP seconds=0\n"), out)

    def test_awake_display_updates_at_once(self):
        self.wake("cold", awake=1500)
        p = self.start("button", awake=4000)
        time.sleep(1)
        t0 = time.monotonic()
        self.mock("card", id=2)
        for line in p.stdout:
            if line.startswith("SHOWN"):
                break
        self.assertLess(time.monotonic() - t0, 3)
        self.assertIn("SLEEP seconds=900", p.communicate(timeout=30)[0])

    def test_mock_answers_like_the_server(self):
        srv, url = mock_server.serve(["--port", "0"])
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        self.url = url
        contract.check(url, lambda code: self.mock("approve"), lambda card: self.mock("card", id=card))

    def test_other_panels(self):
        self.wake("cold", awake=1500)
        for i, panel in enumerate(["792x528x1x270", "800x480x2x90", "99x130x2x0"]):
            self.mock("card", id=i + 1)
            self.assertIn("DRAW card", self.wake("timer", panel=panel), panel)


class Release(unittest.TestCase):
    def test_warning_goes_on_top_once(self):
        once = release_notice.with_notice("## Changes\r\n\r\n- a\n", "v1.2.3")
        self.assertLess(once.index("never run on real hardware"), once.index("## Changes\n\n- a"))
        self.assertIn("/blob/v1.2.3/README.md#flashing-safety", once)
        self.assertIn("Never flash it onto a USB-locked unit", once)
        self.assertEqual(release_notice.with_notice(once, "v1.2.3"), once)
        self.assertEqual(release_notice.with_notice("\n", "v1.2.3").count("STOP"), 1)
        with open(os.path.join(ROOT, "README.md")) as f:
            self.assertIn("\n## Flashing safety\n", f.read())  # what the link names

    def test_licence_texts(self):
        # The two libraries are only unpacked by a firmware build.
        with tempfile.TemporaryDirectory() as d:
            for lib, name in (("ArduinoJson", "LICENSE.txt"), ("WiFiManager", "LICENSE")):
                os.mkdir(os.path.join(d, lib))
                with open(os.path.join(d, lib, name), "w") as f:
                    f.write(f"Copyright {lib}\n")
            text = package_release.licenses(d)
            for want in ("Copyright ArduinoJson", "Copyright WiFiManager", "(c) 2026 FreeInk", "Open X4 E-Paper",
                         "(c) Project Nayuki", "LESSER GENERAL PUBLIC", "Apache License", "arduino-esp32/tree/3.3.12",
                         "Swedish Institute", "Jouni Malinen"):
                self.assertIn(want, text)
            self.assertNotIn("#pragma once", text)
            os.remove(os.path.join(d, "WiFiManager", "LICENSE"))
            with self.assertRaises(FileNotFoundError):
                package_release.licenses(d)


if __name__ == "__main__":
    unittest.main()
