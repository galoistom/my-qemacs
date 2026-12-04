#!/usr/bin/env python3
"""Check configured faces and a live font change on an X11 desktop."""

from pathlib import Path
import shutil
import subprocess
import tempfile

from test_images import editor
from test_zoom import text_width, zoom_key


INIT = '''
(qe-set-var "gui-font-file" "~/first.ttf")
(qe-set-var "gui-italic-font-file" "~/first.ttf")
(qe-set-var "gui-icon-font-file" "~/first.ttf")
(qe-set-var "gui-cursor-trail" 180)
(qe-set-var "gui-cursor-trail-threshold" 2)
(qe-define-command "switch-test-face"
  (lambda () (qe-set-var "gui-font-file" "~/second.ttf")))
(qe-bind "f8" "switch-test-face")
'''


def main():
    # Use fonts with different advances for 'M' rather than relying on a
    # particular GUI default, which depends on the host's installed fonts.
    paths = [Path(subprocess.check_output(["fc-match", "-f", "%{file}", family], text=True))
             for family in ("DejaVu Sans Mono", "DejaVu Sans")]
    if paths[0] == paths[1] or not all(p.is_file() for p in paths):
        print("SKIP: test requires two different Fontconfig faces")
        return
    with tempfile.TemporaryDirectory(prefix="qe-gui-fonts-") as tmp:
        work = Path(tmp)
        for src, name in zip(paths, ("first.ttf", "second.ttf")):
            shutil.copyfile(src, work / name)
        (work / ".qe").mkdir()
        (work / ".qe" / "init.scm").write_text(INIT)
        (work / "sample.txt").write_text("M" * 32 + "\n")
        with editor(work, "--free-all", "sample.txt", load_init=True) as window:
            primary = text_width(window)
            switched = zoom_key(window, "F8", primary)
            assert switched > primary * 1.15, (primary, switched)
    print("PASS font file configuration, live replacement and clean shutdown")


if __name__ == "__main__":
    main()
