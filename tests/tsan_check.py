#!/usr/bin/env python3
"""Reads ThreadSanitizer's logs and fails on the reports that are Trance's.

    tests/tsan_check.py build-tsan/tsan-logs/tsan.*

Against a Qt not built for ThreadSanitizer, it also reports races inside the
libraries (Qt, Mesa, glib, X11), which synchronize where it can't see. Those
can't be suppressed by name, as the libraries carry no symbols, and leaving
out whole libraries would hide Trance's races too, since every stack passes
through Qt. So a report counts as Trance's when, on either side, the first
frame that isn't ThreadSanitizer's own is in Trance's code. A race inside Qt
that Trance only causes, by calling it from two threads, isn't caught this
way: a run against a Qt built for ThreadSanitizer is what catches those.
"""

import collections
import re
import sys

OURS = {"trance", "trance_tests"}
SIDES = re.compile(r"\n  (?=(?:Write|Read|Previous|Atomic|Mutex|Location|Thread|Cycle))")
ACCESS = re.compile(r"(Write|Read|Previous|Atomic|Mutex M\d+ acquired)")
FRAME = re.compile(r"#\d+ .*?\(([^()+]+)\+0x")


def module(path):
    return path.rsplit("/", 1)[-1]


def first_frames(report):
    """The module of the first frame not in ThreadSanitizer, for each side."""
    found = []
    for block in SIDES.split(report):
        if not ACCESS.match(block.lstrip()):
            continue
        libs = [module(m.group(1)) for m in FRAME.finditer(block)]
        libs = [lib for lib in libs if not lib.startswith("libtsan")]
        found.append(libs[0] if libs else "?")
    if not found:
        # Reports without access sides (a double lock, say): their own stack.
        libs = [module(m.group(1)) for m in FRAME.finditer(report)]
        libs = [lib for lib in libs if not lib.startswith("libtsan")]
        found.append(libs[0] if libs else "?")
    return found


def main(paths):
    ours, theirs = [], collections.Counter()
    for path in paths:
        with open(path, errors="replace") as log:
            text = log.read()
        if "CHECK failed" in text:
            print(f"{path}: ThreadSanitizer itself failed a check; see the log.")
            ours.append(text[text.index("CHECK failed") - 200:][:2000])
        # A crash is Trance's to look at, wherever it happened.
        crash = re.search(r"ERROR: ThreadSanitizer: .*", text)
        if crash:
            ours.append("\n" + text[crash.start():][:4000])
        for report in text.split("=================="):
            match = re.search(r"WARNING: ThreadSanitizer: ([a-z -]+)", report)
            if not match:
                continue
            sides = first_frames(report)
            if any(side in OURS for side in sides):
                ours.append(report)
            else:
                theirs[f"{match.group(1).strip()}: {' vs '.join(sorted(set(sides)))}"] += 1
    for kind, count in theirs.most_common():
        print(f"not Trance's: {count} x {kind}")
    for report in ours:
        print("=" * 72 + report)
    print(f"{len(ours)} report(s) in Trance's code, {sum(theirs.values())} in the libraries.")
    return 1 if ours else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
