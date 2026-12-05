#!/usr/bin/env python3
"""Check Linux CJK fallback and the glyph under an opaque GUI cursor (X11)."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
from unittest.mock import patch

from test_images import editor, snapshot, xdotool


CJK_PATTERN = ("Sarasa Mono SC,Noto Sans Mono CJK SC,Noto Sans CJK SC,sans-serif:"
               "lang=zh-cn:charset=4e2d 6587:scalable=true")


def fc_match(pattern, fmt):
    return subprocess.check_output(["fc-match", "-f", fmt, pattern], text=True)


def main():
    latin = Path(fc_match("DejaVu Sans Mono:style=Book", "%{file}"))
    # Fontconfig returns a match even when no installed face has the requested
    # glyphs. Require an actual CJK font and a Latin primary for this test.
    langs = fc_match(CJK_PATTERN, "%{lang}").split("|")
    if not latin.is_file() or "DejaVuSansMono" not in latin.name or "zh-cn" not in langs:
        print("SKIP: need DejaVu Sans Mono and a Chinese font")
        return
    with tempfile.TemporaryDirectory(prefix="qe-gui-cjk-") as tmp:
        work = Path(tmp)
        shutil.copyfile(latin, work / "latin.ttf")
        (work / ".qe").mkdir()
        (work / ".qe/init.scm").write_text('''
(qe-set-var "gui-font-file" "~/latin.ttf")
(qe-set-var "gui-font-size" 28)
(qe-set-var "gui-cursor-trail" 0)
(qe-set-var "gui-cursor-opacity" 255)
(qe-define-command "goto-test-glyph" (lambda () (qe-goto-char 4)))
(qe-bind "f8" "goto-test-glyph")
''')
        (work / "sample.txt").write_text(" \n  中  文  中\n", encoding="utf-8")
        # Keep user-installed Fontconfig fonts visible under the test HOME.
        data = os.environ.get("XDG_DATA_HOME") or str(Path.home() / ".local/share")
        with patch.dict(os.environ, XDG_DATA_HOME=data), editor(work, "sample.txt", load_init=True) as window:
            before = snapshot(window).crop((0, 0, 230, 95))
            px = before.load()
            # The default foreground is light, and the syntax is plain text.
            # Distinct Han characters must give different masks. Allow for
            # a little subpixel placement variation between the two 中 glyphs.
            rows = range(38, 85)
            columns = [x for x in range(230) if any(min(px[x, y]) > 125 for y in rows)]
            groups = []
            for x in columns:
                if not groups or x - groups[-1][-1] > 12:
                    groups.append([])
                groups[-1].append(x)
            assert len(groups) == 3, groups
            masks = [{(x - group[0], y) for x in group for y in rows
                      if min(px[x, y]) > 125} for group in groups]
            assert len(masks[0] ^ masks[1]) > len(masks[0] ^ masks[2]) + 20, \
                "CJK text rendered as replacement glyphs"

            ink = {(x + groups[0][0], y) for x, y in masks[0]}
            for _ in range(3):
                xdotool("keydown", "F8")
                try:
                    time.sleep(0.06)
                finally:
                    xdotool("keyup", "F8")
                time.sleep(0.08)
                after = snapshot(window).crop((0, 0, 230, 95)).load()
                dark = sum(max(after[x, y]) < 150 for x, y in ink)
                white = any(after[x, y] == (255, 255, 255)
                            for x in groups[0] for y in rows if (x, y) not in ink)
                if dark > 0.8 * len(ink) and white:
                    break
            else:
                raise AssertionError("the cursor did not paint dark lettering on white")
    print("PASS distinct CJK glyphs and dark text inside the solid white cursor")


if __name__ == "__main__":
    main()
