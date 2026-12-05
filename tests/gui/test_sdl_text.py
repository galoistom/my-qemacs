#!/usr/bin/env python3
"""Smoke-test SDL3 text events and editor key chords on an X11 server."""

import os
from pathlib import Path
import tempfile
import time

os.environ.setdefault("QE_GUI_TEST_BINARY", str(Path(__file__).resolve().parents[2] / "qegui-sdl"))
from test_images import editor, modified, xdotool


def main():
    with tempfile.TemporaryDirectory(prefix="qe-sdl-text-") as path:
        work = Path(path)
        doc = work / "sample.txt"
        doc.touch()
        with editor(work, doc.name):
            xdotool("key", "--delay", "120", "a", "b", "c")
            time.sleep(0.12)
            modified("ctrl", "j", "s")
            saved = doc.read_text(encoding="utf-8")
            assert saved == "abc", repr(saved)
    print("PASS SDL3 delivers text once and preserves the editor save chord")


if __name__ == "__main__":
    main()
