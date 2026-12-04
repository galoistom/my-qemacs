## Cursor motion stays in the presentation layer: the real caret always
## snaps to the new cell. A global 4-corner exponential-decay quad trails
## behind it across panes and the minibuffer (Kitty-style).

import std/math

type
  CursorRect* = tuple[x, y, w, h: cint]
  TrailQuad* = array[4, tuple[x, y: float32]]
  CursorTrail* = object
    target*: CursorRect
    haveTarget*, active*: bool
    cornerX*, cornerY*: array[4, float32]
    lastTime: float64
    haveTime: bool

const
  CornerDirX = [-1.0f, 1.0f, 1.0f, -1.0f]
  CornerDirY = [-1.0f, -1.0f, 1.0f, 1.0f]
  DecayFastRatio = 0.22f
  ConvergeEpsilon = 0.5f
  MaxStepDt = 0.05
  Ln1024 = 6.9314718f  # 10 * ln(2), matching exp2(-10 * dt / decay)

proc targetCorner(r: CursorRect, i: int): tuple[x, y: float32] {.inline.} =
  case i
  of 0: (float32(r.x), float32(r.y))
  of 1: (float32(r.x + r.w), float32(r.y))
  of 2: (float32(r.x + r.w), float32(r.y + r.h))
  else: (float32(r.x), float32(r.y + r.h))

proc snapCorners(trail: var CursorTrail) =
  for i in 0 .. 3:
    let (cx, cy) = targetCorner(trail.target, i)
    trail.cornerX[i] = cx
    trail.cornerY[i] = cy
  trail.active = false

proc cancel*(trail: var CursorTrail) =
  trail.haveTarget = false
  trail.active = false
  trail.haveTime = false

proc snap*(trail: var CursorTrail) =
  if trail.haveTarget:
    trail.snapCorners()
  else:
    trail.active = false

proc track*(trail: var CursorTrail, target: CursorRect, durationMs, threshold: cint) =
  let previous = trail.target
  if not trail.haveTarget or durationMs <= 0:
    trail.target = target
    trail.haveTarget = true
    trail.snapCorners()
    return

  if target == previous:
    return

  let dx = abs(target.x - previous.x)
  let dy = abs(target.y - previous.y)
  # Use min cell size so stepping between ASCII and wide CJK glyphs still counts as 1 cell.
  let cellW = max(1.cint, min(target.w, previous.w))
  let cellH = max(1.cint, min(target.h, previous.h))
  let cellsMoved = (dx + cellW div 2) div cellW + (dy + cellH div 2) div cellH

  trail.target = target
  if threshold <= 0 or trail.active or cellsMoved >= threshold:
    trail.active = true
  else:
    trail.snapCorners()

proc advance*(trail: var CursorTrail, now: float64, durationMs: cint): bool =
  var dt: float64
  if not trail.haveTime:
    trail.lastTime = now
    trail.haveTime = true
    dt = 1.0 / 60.0
  else:
    dt = clamp(now - trail.lastTime, 0.0, MaxStepDt)
    trail.lastTime = now

  if durationMs <= 0:
    if trail.haveTarget:
      trail.snapCorners()
    return false

  if not trail.active or not trail.haveTarget:
    return false

  if dt <= 0.0:
    return true

  let decaySlow = max(0.01f, float32(durationMs) / 1000.0f)
  let decayFast = max(0.005f, decaySlow * DecayFastRatio)

  var dx, dy, dot: array[4, float32]
  var moving: array[4, bool]
  var minDot = high(float32)
  var maxDot = low(float32)

  for i in 0 .. 3:
    let (tx, ty) = targetCorner(trail.target, i)
    dx[i] = tx - trail.cornerX[i]
    dy[i] = ty - trail.cornerY[i]
    let dist = sqrt(dx[i] * dx[i] + dy[i] * dy[i])
    if dist >= 1e-6f:
      moving[i] = true
      dot[i] = (dx[i] * CornerDirX[i] + dy[i] * CornerDirY[i]) / dist
      if dot[i] < minDot: minDot = dot[i]
      if dot[i] > maxDot: maxDot = dot[i]

  var anyRemaining = false
  let dotSpan = maxDot - minDot
  for i in 0 .. 3:
    let (tx, ty) = targetCorner(trail.target, i)
    if moving[i]:
      let decay =
        if dotSpan < 1e-5f:
          decaySlow
        else:
          decaySlow + (decayFast - decaySlow) * ((dot[i] - minDot) / dotSpan)
      let step = 1.0f - exp(-Ln1024 * float32(dt) / decay)
      trail.cornerX[i] += dx[i] * step
      trail.cornerY[i] += dy[i] * step
    if abs(tx - trail.cornerX[i]) > ConvergeEpsilon or
        abs(ty - trail.cornerY[i]) > ConvergeEpsilon:
      anyRemaining = true

  if not anyRemaining:
    trail.snapCorners()
    return false

  return true

proc quad*(trail: CursorTrail): TrailQuad =
  for i in 0 .. 3:
    result[i] = (trail.cornerX[i], trail.cornerY[i])
