#!/usr/bin/env python3
"""The warning that goes with every release, from scripts/README-FIRST.in.md.

    gh release view TAG --json body --jq .body | python3 scripts/release_notice.py TAG > notes.md

Reads a release body and writes it back with the warning on top. A body that
already has one gets the current text instead, so running it again is harmless.
package_release.py attaches the same text as README-FIRST.txt.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BEGIN, END = "<!-- flashing-warning -->", "<!-- /flashing-warning -->"


def notice(tag):
    with open(os.path.join(ROOT, "scripts", "README-FIRST.in.md"), encoding="utf-8") as f:
        return f.read().replace("@TAG@", tag)


def with_notice(body, tag):
    body = body.replace("\r\n", "\n")
    body = re.sub(re.escape(BEGIN) + ".*?" + re.escape(END), "", body, flags=re.S).strip()
    return f"{BEGIN}\n{notice(tag)}{END}\n" + (f"\n{body}\n" if body else "")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.stdout.write(with_notice(sys.stdin.read(), sys.argv[1]))
