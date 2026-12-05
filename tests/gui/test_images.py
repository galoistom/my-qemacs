#!/usr/bin/env python3
"""Pixel-level qegui image smoke test (X11 desktop, Pillow, xdotool, ImageMagick)."""

from contextlib import contextmanager
import io
import os
from pathlib import Path
import subprocess
import tempfile
import time

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parents[2]
GUI = Path(os.environ.get("QE_GUI_TEST_BINARY", ROOT / "qegui")).resolve()
RED = (250, 20, 35)
BLUE = (20, 55, 245)
GREEN = (30, 220, 70)
YELLOW = (250, 225, 30)


def xdotool(*args):
    return subprocess.check_output(("xdotool", *args), text=True, timeout=8).strip()


def modified(modifier, *keys):
    # The GUI samples modifier state per frame; hold it across frames.
    xdotool("keydown", modifier)
    try:
        time.sleep(0.05)
        xdotool("key", "--delay", "130", *keys)
        time.sleep(0.05)
    finally:
        xdotool("keyup", modifier)


def snapshot(window):
    png = subprocess.check_output(("import", "-window", window, "png:-"))
    return Image.open(io.BytesIO(png)).convert("RGB")


def near(actual, expected, tolerance=5):
    return max(abs(a - b) for a, b in zip(actual, expected)) <= tolerance


def inspect_png(frame):
    """Find the red top edge, then sample the other quadrants and alpha."""
    bounds = None
    for y in range(10, frame.height // 2, 3):
        xs = [x for x in range(frame.width) if near(frame.getpixel((x, y)), RED)]
        if len(xs) > 25:
            bounds = (xs[0], xs[-1] + 1, y)
            break
    assert bounds, "red (top-left) quadrant not found"
    x, mid, top = bounds
    quarter = (mid - x) // 2
    height = quarter  # each quadrant is 2:1, like the whole image
    px = frame.getpixel
    assert near(px((mid + quarter, top + height // 2)), BLUE), "blue quadrant misplaced"
    assert near(px((x + quarter // 2, top + height + height // 2)), GREEN), "green quadrant misplaced"
    background = px((12, 12))
    alpha = tuple((a + b) // 2 for a, b in zip(background, YELLOW))
    assert near(px((mid + quarter, top + height + height // 2)), alpha), "wrong alpha blend"
    assert near(px((x + quarter + quarter // 2, top + height + height // 2)), background), \
        "fully transparent pixels did not show the background"
    assert abs(mid - frame.width / 2) <= 12, "image not horizontally centered"


@contextmanager
def editor(work, *args, load_init=False):
    env = {**os.environ, "HOME": str(work)}
    options = [] if load_init else ["-q"]
    with subprocess.Popen((str(GUI), *options, *args), cwd=work, env=env,
                          stdout=subprocess.DEVNULL) as proc:
        try:
            window = xdotool("search", "--sync", "--onlyvisible", "--pid", str(proc.pid),
                             "--name", "QEmacs").splitlines()[-1]
            xdotool("windowfocus", "--sync", window)
            time.sleep(0.5)
            yield window
            modified("ctrl", "x", "c")
            assert proc.wait(timeout=4) == 0, "qegui did not exit cleanly"
        finally:
            if proc.poll() is None:
                proc.terminate()


def main():
    with tempfile.TemporaryDirectory(prefix="qe-gui-image-") as tmp:
        work = Path(tmp)
        image = Image.new("RGBA", (300, 150))
        draw = ImageDraw.Draw(image)
        draw.rectangle((0, 0, 149, 74), fill=(*RED, 255))
        draw.rectangle((150, 0, 299, 74), fill=(*BLUE, 255))
        draw.rectangle((0, 75, 74, 149), fill=(*GREEN, 255))
        draw.rectangle((150, 75, 299, 149), fill=(*YELLOW, 128))
        image.save(work / "sample.png")
        Image.new("RGB", (280, 140), (182, 62, 213)).save(work / "sample.jpg", quality=95)
        with editor(work, "sample.png") as window:
            inspect_png(snapshot(window))
        with editor(work, "sample.jpg") as window:
            jpeg = snapshot(window)
            assert near(jpeg.getpixel((jpeg.width // 2, jpeg.height // 2)), (182, 62, 213)), \
                "JPEG did not display"
    print("PASS PNG color/orientation/alpha, JPEG and GUI shutdown")


if __name__ == "__main__":
    main()
