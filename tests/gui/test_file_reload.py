#!/usr/bin/env python3
"""Verify idle reloading and focused-file conflicts under X11."""

import os
from pathlib import Path
import subprocess
import tempfile
import time

from test_images import editor, snapshot, xdotool


def line_pixels(window):
    # Exclude the blinking cursor and the mode line.
    return snapshot(window).crop((40, 0, 230, 18)).tobytes()


def wait_for(predicate):
    for _ in range(16):
        if predicate():
            return
        time.sleep(0.10)
    raise AssertionError("buffer display did not change as expected")


def main():
    with tempfile.TemporaryDirectory(prefix="qe-gui-reload-") as tmp:
        work = Path(tmp)
        doc = work / "sample.txt"
        initial = "A" * 24 + "\n"
        doc.write_text(initial)
        # Force a same-size change within the same mtime second.
        second = doc.stat().st_mtime_ns // 10**9 * 10**9
        os.utime(doc, ns=(second, second + 10**6))
        with editor(work, doc.name) as window:
            original = line_pixels(window)
            replacement = work / "replacement.txt"
            replacement.write_text("W" * 24 + "\n")
            os.utime(replacement, ns=(second, second + 10**6))
            replacement.replace(doc)  # same size and timestamp, different inode
            wait_for(lambda: line_pixels(window) != original)

            doc.write_text(initial)
            os.utime(doc, ns=(second, second + 2 * 10**6))
            wait_for(lambda: line_pixels(window) == original)
            doc.write_text("W" * 24 + "\n")
            os.utime(doc, ns=(second, second + 3 * 10**6))
            wait_for(lambda: line_pixels(window) != original)

            clean = line_pixels(window)
            # Hold the key across frames to ensure XTest input is processed.
            xdotool("keydown", "z")
            try:
                time.sleep(0.08)
            finally:
                xdotool("keyup", "z")
            wait_for(lambda: line_pixels(window) != clean)
            dirty = line_pixels(window)
            doc.write_text(initial)
            os.utime(doc, ns=(second, second + 4 * 10**6))
            time.sleep(0.75)
            assert line_pixels(window) == dirty, "idle reload overwrote unsaved text"

            # Returning focus must offer the existing conflict prompt.
            other = subprocess.Popen(["xmessage", "-title", "qe-reload-focus-probe",
                                      "-geometry", "+600+500", "focus-test"], stdout=subprocess.DEVNULL)
            try:
                wid = xdotool("search", "--sync", "--onlyvisible", "--name",
                              "^qe-reload-focus-probe$").splitlines()[-1]
                xdotool("windowfocus", "--sync", wid)
                time.sleep(0.18)
                xdotool("windowfocus", "--sync", window)
                time.sleep(0.18)
                assert line_pixels(window) == dirty, "focus reload overwrote unsaved text"
                xdotool("key", "y")
                wait_for(lambda: line_pixels(window) == original)
            finally:
                other.terminate()
                other.wait(timeout=4)
    print("PASS idle external changes reload; dirty work survives until accepting the focus conflict")


if __name__ == "__main__":
    main()
