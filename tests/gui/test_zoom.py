#!/usr/bin/env python3
"""Exercise init.scm and GUI font zoom on an X11 desktop (requires s7)."""

from pathlib import Path
import tempfile
import time

from test_images import editor, snapshot, xdotool

INIT = '''
(if (not (and (string=? (qe-key-binding "M-[") "gui-zoom-in")
              (string=? (qe-key-binding "M-]") "gui-zoom-out")
              (string=? (qe-key-binding "C-0") "gui-zoom-reset")))
    (error 'zoom-test "default GUI zoom bindings are missing"))
(if (not (and (qe-set-var "gui-font-size" 20)
              (qe-set-var "gui-font-zoom-step" 6)
              (not (qe-set-var "gui-font-size" 4294967318))
              (not (qe-set-var "gui-font-zoom-step" 0))))
    (error 'zoom-test "GUI zoom variable validation failed"))
(qe-cmd "gui-zoom-in")
(if (not (= (qe-get-var "gui-current-font-size") 26))
    (error 'zoom-test "zoom in did not use the configured step"))
(qe-cmd "gui-zoom-out")
(if (not (= (qe-get-var "gui-current-font-size") 20))
    (error 'zoom-test "zoom out did not use the configured step"))
(qe-cmd "gui-zoom-out")
(qe-cmd "gui-zoom-reset")
(if (not (= (qe-get-var "gui-current-font-size") 20))
    (error 'zoom-test "reset did not restore the configured size"))
(qe-bind "f8" "gui-zoom-in")
(qe-bind "f9" "gui-zoom-out")
(qe-bind "f10" "gui-zoom-reset")
(qe-bind "M-[" "gui-zoom-out")
(qe-bind "M-]" "gui-zoom-in")
'''


def text_width(window):
    image = snapshot(window)
    pixels = image.load()
    # Ignore the coloured cursor and background, and measure the bright
    # foreground of the first line (the file contains just this one line).
    xs = [x for y in range(60) for x in range(min(760, image.width))
          if min(pixels[x, y]) >= 145]
    assert xs, "the sample text was not visible (or init.scm raised an error)"
    return max(xs) + 1


def zoom_key(window, key, before):
    # XWayland compositors can miss an XTest keystroke just after a
    # focus change. Retry only if the rendered size is still unchanged.
    for _ in range(3):
        xdotool("keydown", key)
        try:
            time.sleep(0.06)
        finally:
            xdotool("keyup", key)
        time.sleep(0.3)
        after = text_width(window)
        if after != before:
            return after
    raise AssertionError(f"{key} did not change the rendered size ({before})")


def main():
    with tempfile.TemporaryDirectory(prefix="qe-gui-zoom-") as path:
        work = Path(path)
        (work / ".qe").mkdir()
        (work / ".qe" / "init.scm").write_text(INIT)
        (work / "sample.txt").write_text("M" * 32 + "\n")
        with editor(work, "sample.txt") as window:
            default = text_width(window)
        with editor(work, "sample.txt", load_init=True) as window:
            base = text_width(window)
            assert base > default * 1.15, (default, base)
            enlarged = zoom_key(window, "F8", base)
            assert enlarged > base * 1.17, (base, enlarged)
            restored = zoom_key(window, "F9", enlarged)
            assert restored < enlarged, (base, enlarged, restored)
            if restored != base:
                after = zoom_key(window, "F10", restored)
                assert abs(after - base) <= 3, (base, restored, after)
            reduced = zoom_key(window, "F9", base)
            assert reduced < base * 0.83, (base, reduced)
            reset = zoom_key(window, "F10", reduced)
            assert abs(reset - base) <= 3, (base, reduced, reset)

            xdotool("keydown", "Alt_L")
            try:
                time.sleep(0.05)
                bracket_reduced = zoom_key(window, "bracketleft", reset)
                assert bracket_reduced < reset, (reset, bracket_reduced)
                bracket_restored = zoom_key(window, "bracketright", bracket_reduced)
                assert abs(bracket_restored - base) <= 3, (base, bracket_restored)
            finally:
                xdotool("keyup", "Alt_L")

            xdotool("mousemove", "--window", window, "50", "150")
            for _ in range(3):
                xdotool("keydown", "Control_L")
                try:
                    time.sleep(0.08)
                    xdotool("click", "4")
                    time.sleep(0.3)
                finally:
                    xdotool("keyup", "Control_L")
                if text_width(window) > base:
                    break
            else:
                raise AssertionError("Ctrl-wheel did not enlarge the text")
    print("PASS init.scm font size, zoom step, custom keys, swapped Meta brackets, reset and Ctrl-wheel")


if __name__ == "__main__":
    main()
