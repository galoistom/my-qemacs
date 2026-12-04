import std/math
import ../../gui/cursor_trail

const
  CellW = 10.cint
  CellH = 20.cint
  FrameDt = 1.0 / 60.0

proc rectAt(x, y: cint, w = CellW, h = CellH): CursorRect =
  (x, y, w, h)

# 1. Initial placement never animates.
var trail: CursorTrail
trail.track(rectAt(0, 0), 280, 1)
doAssert not trail.advance(1.0, 280)
doAssert trail.quad()[0] == (0.0f, 0.0f)
doAssert trail.quad()[2] == (10.0f, 20.0f)

# 2. 1-cell horizontal move with threshold = 1 animates immediately on frame 0
#    and leading corners (TR/BR) move faster than trailing corners (TL/BL).
trail.track(rectAt(10, 0), 280, 1)
doAssert trail.advance(1.0 + FrameDt, 280)
let hq = trail.quad()
# Right move: TR(1) & BR(2) lead towards x=20, TL(0) & BL(3) trail from x=0 towards x=10.
doAssert hq[1].x - 10.0f > hq[0].x
doAssert hq[2].x - 10.0f > hq[3].x
doAssert hq[0].x > 0.0f and hq[0].x < 10.0f
doAssert hq[1].x > 10.0f and hq[1].x <= 20.0f

# 3. 1-cell vertical move with threshold = 1 animates with bottom corners leading.
var vTrail: CursorTrail
vTrail.track(rectAt(0, 0), 280, 1)
doAssert not vTrail.advance(0.0, 280)
vTrail.track(rectAt(0, 20), 280, 1)
doAssert vTrail.advance(FrameDt, 280)
let vq = vTrail.quad()
doAssert vq[2].y - 20.0f > vq[0].y
doAssert vq[3].y - 20.0f > vq[1].y

# 4. Diagonal move produces 3 distinct speeds: leading BR(2) fastest,
#    side corners TR(1)/BL(3) intermediate, trailing TL(0) slowest.
var dTrail: CursorTrail
dTrail.track(rectAt(0, 0), 280, 1)
doAssert not dTrail.advance(0.0, 280)
dTrail.track(rectAt(100, 100), 280, 1)
doAssert dTrail.advance(FrameDt, 280)
let dq = dTrail.quad()
let leadFrac = (dq[2].x - 10.0f) / 100.0f
let sideFrac1 = (dq[1].x - 10.0f) / 100.0f
let sideFrac2 = dq[3].x / 100.0f
let tailFrac = dq[0].x / 100.0f
doAssert leadFrac > sideFrac1 and sideFrac1 > tailFrac
doAssert abs(sideFrac1 - sideFrac2) < 0.02f

# 5. Repaints at the same cell do not stall or reset convergence.
var t = 1.0 + FrameDt
for _ in 0 ..< 60:
  trail.track(rectAt(10, 0), 280, 1)
  t += FrameDt
  discard trail.advance(t, 280)
doAssert not trail.advance(t + FrameDt, 280)
doAssert trail.quad()[0] == (10.0f, 0.0f)
doAssert trail.quad()[2] == (20.0f, 20.0f)

# 6. Global jump across panes (e.g. main buffer -> minibuffer at y=780) animates cleanly.
trail.track(rectAt(40, 780), 280, 1)
doAssert trail.advance(t + 2.0 * FrameDt, 280)
let mq = trail.quad()
doAssert mq[2].y > mq[0].y
doAssert mq[0].y > 0.0f and mq[0].y < 780.0f

# 7. ASCII-to-wide-CJK 1-cell step still triggers at threshold = 1.
var wideTrail: CursorTrail
wideTrail.track(rectAt(0, 0, 20, 20), 280, 1)
doAssert not wideTrail.advance(0.0, 280)
wideTrail.track(rectAt(20, 0, 10, 20), 280, 1)
doAssert wideTrail.advance(FrameDt, 280)

# 8. Threshold = 2 skips 1-cell move when idle, keeps active trail running on follow-up 1-cell step,
#    and threshold = 0 animates any movement.
var thTrail: CursorTrail
thTrail.track(rectAt(0, 0), 280, 2)
doAssert not thTrail.advance(0.0, 280)
thTrail.track(rectAt(10, 0), 280, 2)
doAssert not thTrail.advance(FrameDt, 280)
thTrail.track(rectAt(40, 0), 280, 2)
doAssert thTrail.advance(2.0 * FrameDt, 280)
thTrail.track(rectAt(50, 0), 280, 2)
doAssert thTrail.advance(3.0 * FrameDt, 280)

var zeroTh: CursorTrail
zeroTh.track(rectAt(0, 0), 280, 0)
doAssert not zeroTh.advance(0.0, 280)
zeroTh.track(rectAt(1, 0), 280, 0)
doAssert zeroTh.advance(FrameDt, 280)

# 9. snap() stops animation while preserving haveTarget (next move animates);
#    cancel() clears haveTarget (next track snaps); durationMs = 0 disables trail.
trail.snap()
doAssert not trail.advance(t + 3.0 * FrameDt, 280)
trail.track(rectAt(120, 0), 280, 1)
doAssert trail.advance(t + 4.0 * FrameDt, 280)

trail.cancel()
trail.track(rectAt(200, 0), 280, 1)
doAssert not trail.advance(t + 5.0 * FrameDt, 280)

trail.track(rectAt(300, 0), 0, 1)
doAssert not trail.advance(t + 6.0 * FrameDt, 0)

echo "PASS 4-corner exponential trail, short moves, diagonal asymmetry, global jumps, snap and cancel"
