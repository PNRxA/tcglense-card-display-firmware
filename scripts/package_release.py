#!/usr/bin/env python3
"""Collect a built firmware into named release assets plus SHA256SUMS.

    pio run -e x4pro -t merged
    python3 scripts/package_release.py --version 1.2.3 --env x4pro --out dist

Reads .pio/build/<env>/flash_args.json (written by scripts/pio_merged.py) and
writes, for env <env> (x4pro, x4, x3 or x4classic):

    tcglense-card-display-<version>-<env>-full.bin        bootloader..app, flash at 0x0
    tcglense-card-display-<version>-<env>-app.bin         firmware.bin, flash at 0x10000
    tcglense-card-display-<version>-<env>-bootloader.bin  0x0
    tcglense-card-display-<version>-<env>-partitions.bin  0x8000
    tcglense-card-display-<version>-<env>-boot_app0.bin   0xe000
    tcglense-card-display-<version>-LICENSES.txt          every licence text that has
                                                          to travel with the binaries
    README-FIRST.txt                                      the flashing warning
    SHA256SUMS                                            `sha256sum -c` format

Several envs can share one --out: the last three cover all of them.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import sys

from release_notice import ROOT, notice

VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+([-.][0-9A-Za-z.]+)?$")
# Offset -> asset suffix. Anything else in flash_args.json is an error, so a
# layout change can't silently ship an image without a name.
PARTS = {"0x0000": "bootloader", "0x0": "bootloader", "0x8000": "partitions", "0xe000": "boot_app0",
         "0x10000": "app"}
# What the README's flashing commands assume about the images.
CHIP = {"x4pro": "esp32s3", "x4classic": "esp32s3", "x4": "esp32c3", "x3": "esp32c3"}
EXPECTED = {"flash_mode": "dio", "flash_size": "16MB"}


# (title, file), in LICENSES.txt's order. "libdeps:" = where PlatformIO unpacked the
# pinned library for this env. Keep in step with THIRD_PARTY_NOTICES.md.
LICENSES = [
    ("TCGLense card display firmware", "LICENSE"),
    ("Third-party code: what is used, and where its source is", "THIRD_PARTY_NOTICES.md"),
    ("FreeInk SDK", "third_party/freeink-sdk/LICENSE"),
    ("FreeInk SDK: NOTICE, with the Open X4 E-Paper licence", "third_party/freeink-sdk/NOTICE"),
    ("QR Code generator", "lib/qrcodegen/src/qrcodegen.h"),
    ("ArduinoJson", "libdeps:ArduinoJson/LICENSE.txt"),
    ("WiFiManager", "libdeps:WiFiManager/LICENSE"),
    ("arduino-esp32: GNU LGPL 2.1", "licenses/arduino-esp32-LGPL-2.1.md"),
    ("ESP-IDF and Mbed TLS: Apache License 2.0", "licenses/esp-idf-Apache-2.0.txt"),
    ("ESP-IDF: copyrights of its components", "licenses/esp-idf-COPYRIGHT.rst"),
    ("FreeRTOS", "licenses/freertos-MIT.md"),
    ("lwIP", "licenses/lwip-COPYING.txt"),
    ("wpa_supplicant", "licenses/wpa_supplicant-README.txt"),
    ("newlib", "licenses/newlib-COPYING.txt"),
]


def license_text(source, libdeps):
    lib = source.startswith("libdeps:")
    path = os.path.join(libdeps, source[len("libdeps:"):]) if lib else os.path.join(ROOT, source)
    with open(path, encoding="utf-8") as f:
        text = f.read()
    if source.endswith(".h"):  # the licence is the file's first comment
        text = re.match(r"/\*(.*?)\*/", text, re.S).group(1)
        text = re.sub(r"^ \* ?", "", text, flags=re.M)
    if not re.search(r"copyright|licen[cs]e", text, re.I):
        raise SystemExit(f"{path}: this is no licence text")
    return text.strip("\n") + "\n"


def licenses(libdeps):
    bar = "=" * 79
    return "\n".join(f"{bar}\n{title}\n{bar}\n\n{license_text(source, libdeps)}" for title, source in LICENSES)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 16), b""):
            h.update(block)
    return h.hexdigest()


def check_merged(path, app_path):
    data = open(path, "rb").read()
    app = open(app_path, "rb").read()
    problems = []
    if data[0x0] != 0xE9:
        problems.append("no ESP image magic 0xE9 at 0x0 (bootloader)")
    if data[0x8000:0x8002] != b"\xaa\x50":
        problems.append("no partition table magic AA 50 at 0x8000")
    if data[0x10000:] != app:
        problems.append("app at 0x10000 differs from firmware.bin")
    if problems:
        raise SystemExit(f"{path}: " + "; ".join(problems))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", required=True, help="e.g. 1.2.3 (no leading v)")
    ap.add_argument("--env", default="x4pro", choices=sorted(CHIP))
    ap.add_argument("--build-dir", help="default: .pio/build/<env>")
    ap.add_argument("--libdeps-dir", help="default: .pio/libdeps/<env>")
    ap.add_argument("--tag", help="the release's git tag, for links; default: v<version>")
    ap.add_argument("--out", default="dist")
    args = ap.parse_args(argv)

    if not VERSION_RE.fullmatch(args.version):
        ap.error(f"bad version {args.version!r}")
    build_dir = args.build_dir or os.path.join(".pio", "build", args.env)
    with open(os.path.join(build_dir, "flash_args.json")) as f:
        fa = json.load(f)
    for key, want in {**EXPECTED, "chip": CHIP[args.env]}.items():
        if fa.get(key) != want:
            raise SystemExit(f"flash_args.json {key}={fa.get(key)!r}, the README assumes {want!r}"
                             " -- update both together")

    os.makedirs(args.out, exist_ok=True)
    prefix = f"tcglense-card-display-{args.version}-{args.env}"
    assets = []
    app_path = None
    for image in fa["images"]:
        name = PARTS.get(image["offset"])
        if name is None:
            raise SystemExit(f"unexpected image at {image['offset']}: {image['path']}")
        if name == "app":
            app_path = image["path"]
        assets.append((image["path"], f"{prefix}-{name}.bin"))
    if app_path is None:
        raise SystemExit("flash_args.json has no app image at 0x10000")
    check_merged(fa["merged"]["path"], app_path)
    assets.insert(0, (fa["merged"]["path"], f"{prefix}-full.bin"))

    sums_path = os.path.join(args.out, "SHA256SUMS")
    sums = {}
    if os.path.exists(sums_path):
        with open(sums_path) as f:
            sums = {name: digest for digest, name in (line.split() for line in f)}
    names = []
    for src, name in assets:
        shutil.copyfile(src, os.path.join(args.out, name))
        names.append(name)
    libdeps = args.libdeps_dir or os.path.join(".pio", "libdeps", args.env)
    for name, text in ((f"tcglense-card-display-{args.version}-LICENSES.txt", licenses(libdeps)),
                       ("README-FIRST.txt", notice(args.tag or f"v{args.version}"))):
        with open(os.path.join(args.out, name), "w", encoding="utf-8") as f:
            f.write(text)
        names.append(name)
    for name in names:
        dst = os.path.join(args.out, name)
        sums[name] = sha256(dst)
        print(f"{name:60} {os.path.getsize(dst):>9} bytes")
    with open(sums_path, "w") as f:
        f.writelines(f"{digest}  {name}\n" for name, digest in sums.items())
    return 0


if __name__ == "__main__":
    sys.exit(main())
