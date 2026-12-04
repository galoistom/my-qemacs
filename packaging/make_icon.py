#!/usr/bin/env python3
"""Generate the QEmacs application icon.

Outputs (next to this script):
  qemacs.svg                      scalable icon (hicolor scalable/apps)
  icons/qemacs-<size>.png         raster sizes (hicolor <size>x<size>/apps)

Design
  * a purple disc with a white script "E": same visual family as the GNU Emacs icon
  * the E's bottom bar runs on out of the disc and sweeps down into a pointed tail,
    so E + tail is one stroke and the whole silhouette reads as "Q" (QEmacs)

All outlines are drawn here from Bezier spines with variable stroke width.
No path data is taken from the GNU Emacs icon (GPLv3+); only its colour family is echoed.

Usage: python3 packaging/make_icon.py            (needs numpy and rsvg-convert)
"""
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SIZES = (16, 22, 24, 32, 48, 64, 128, 256, 512)

DARK = "#22124a"    # rim / tail outline
DISC = ("#8a98f0", "#6a55d6", "#9630d8")   # top-left -> bottom-right
RIM = ("#33207a", DARK)
DISC_C, DISC_R, DISC_INNER_R = (238, 242), 226, 206

E_OFFSET = (-8, -10)
E_SCALE = 1.0
BAR_W = 42          # stroke width of the E's bottom bar
TAIL = ((408, 367), (446, 394), (480, 460))   # tail control points, in E coordinates
TAIL_TAPER_FROM = 0.70   # fraction of the lower stroke at which the tail starts thinning
TAIL_TAPER_POW = 1.7     # > 1 keeps the bar flowing into the tail without a shoulder
TAIL_OUTLINE = 12        # dark outline around the part of the tail outside the disc


# --- variable-width ribbon -------------------------------------------------

def cubic(p0, p1, p2, p3, n=28):
    t = np.linspace(0.0, 1.0, n)[:, None]
    p0, p1, p2, p3 = (np.array(p, float) for p in (p0, p1, p2, p3))
    return (1 - t) ** 3 * p0 + 3 * (1 - t) ** 2 * t * p1 + 3 * (1 - t) * t ** 2 * p2 + t ** 3 * p3


def spine(segs, n=28):
    """Join cubic segments into one polyline, without duplicated joints."""
    pts = [cubic(*s, n=n)[:-1] for s in segs]
    pts.append(cubic(*segs[-1], n=n)[-1:])
    return np.vstack(pts)


def ribbon(pts, width, cap_start="round", cap_end="round", k=14):
    """Outline of a stroke of varying `width` (scalar or f(s), s in 0..1) along `pts`."""
    seg = np.hypot(*np.diff(pts, axis=0).T)
    s = np.concatenate([[0], np.cumsum(seg)])
    s /= s[-1]
    w = np.array([width(x) for x in s]) / 2.0 if callable(width) else np.full(len(pts), width / 2.0)

    d = np.gradient(pts, axis=0)
    d /= np.maximum(np.hypot(d[:, 0], d[:, 1]), 1e-9)[:, None]
    nrm = np.stack([-d[:, 1], d[:, 0]], axis=1)
    left, right = pts + nrm * w[:, None], pts - nrm * w[:, None]

    def cap(center, tangent, radius, forward):
        a0 = np.arctan2(tangent[1], tangent[0])
        # left side is a0 + pi/2. End cap: left -> right through the front.
        # Start cap (tangent already flipped): right -> left through the back.
        a = np.linspace(a0 + np.pi / 2, a0 - np.pi / 2, k) if forward else np.linspace(a0 - np.pi / 2, a0 - 3 * np.pi / 2, k)
        return center + radius * np.stack([np.cos(a), np.sin(a)], axis=1)

    parts = [left]
    if cap_end == "round" and w[-1] > 0.5:
        parts.append(cap(pts[-1], d[-1], w[-1], True))
    parts.append(right[::-1])
    if cap_start == "round" and w[0] > 0.5:
        parts.append(cap(pts[0], -d[0], w[0], False))
    poly = np.vstack(parts)
    return "M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in poly) + "Z"


# --- the letter --------------------------------------------------------------

def e_paths():
    """Script E as two ribbons meeting at the middle bar's tip.

    upper:   pointed entry at top right -> top bar -> small left arc -> tip
    lower:   tip -> middle bar -> big left arc -> bottom bar -> Q tail, tapering to a point
    outline: the lower stroke widened, drawn under the disc so only the tail's part
             outside the disc shows (keeps the tail legible on light backgrounds)
    """
    ox, oy, sc = E_OFFSET[0], E_OFFSET[1], E_SCALE

    def T(seg):
        return [(ox + x * sc, oy + y * sc) for x, y in seg]

    def taper(s):  # pointed at both ends
        return 40 * sc * np.sin(np.pi * s) ** 0.42

    up = spine([T(s) for s in (
        [(356, 100), (312, 110), (252, 116), (196, 120)],
        [(196, 120), (140, 124), (130, 196), (184, 212)],
        [(184, 212), (228, 226), (286, 236), (346, 246)],
    )])
    lo = spine([T(s) for s in (
        [(346, 246), (286, 256), (214, 264), (168, 286)],
        [(168, 286), (120, 310), (112, 356), (170, 370)],
        [(170, 370), (228, 384), (290, 380), (346, 374)],
        [(346, 374), *TAIL],
    )])

    def bar(extra=0.0):
        def f(s):
            if s < TAIL_TAPER_FROM:
                return BAR_W * sc * min(1.0, s / 0.3) ** 0.45 + extra
            u = (s - TAIL_TAPER_FROM) / (1 - TAIL_TAPER_FROM)
            return BAR_W * sc * (1 - u ** TAIL_TAPER_POW) + extra
        return f

    return (ribbon(up, taper, "point", "point"),
            ribbon(lo, bar(), "point", "point"),
            ribbon(lo, bar(2 * TAIL_OUTLINE), "point", "round"))


def svg():
    up, lo, lo_outline = e_paths()
    return f'''<?xml version="1.0" encoding="UTF-8"?>
<!-- QEmacs application icon. Original artwork generated by packaging/make_icon.py.
     No outline data from the GNU Emacs icon is used. -->
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">
<title>QEmacs</title>
<defs>
<linearGradient id="disc" x1="0.1" y1="0.05" x2="0.9" y2="0.95">
<stop offset="0" stop-color="{DISC[0]}"/><stop offset="0.55" stop-color="{DISC[1]}"/><stop offset="1" stop-color="{DISC[2]}"/>
</linearGradient>
<linearGradient id="rim" x1="0" y1="0" x2="1" y2="1">
<stop offset="0" stop-color="{RIM[0]}"/><stop offset="1" stop-color="{RIM[1]}"/>
</linearGradient>
</defs>
<path d="{lo_outline}" fill="{DARK}"/>
<circle cx="{DISC_C[0]}" cy="{DISC_C[1]}" r="{DISC_R}" fill="url(#rim)"/>
<circle cx="{DISC_C[0]}" cy="{DISC_C[1]}" r="{DISC_INNER_R}" fill="url(#disc)"/>
<path d="{up} {lo}" fill="#ffffff"/>
</svg>
'''


def main():
    out_svg = os.path.join(HERE, "qemacs.svg")
    with open(out_svg, "w", encoding="utf-8") as f:
        f.write(svg())
    os.makedirs(os.path.join(HERE, "icons"), exist_ok=True)
    for size in SIZES:
        out_png = os.path.join(HERE, "icons", f"qemacs-{size}.png")
        subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size), "-f", "png", "-o", out_png, out_svg], check=True)
    print(f"wrote {out_svg} and {len(SIZES)} PNGs in {os.path.join(HERE, 'icons')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
