## Cursor motion stays in the presentation layer: the real caret always
## snaps to the new cell. Only the fading tail interpolates between frames.

type
  CursorRect* = tuple[x, y, w, h: cint]
  TrailSample* = tuple[x, y, opacity: float32]
  CursorTrail* = object
    target, clip: CursorRect
    haveTarget, active: bool
    fromX, fromY: float32
    started, duration: float64

proc cancel*(trail: var CursorTrail) =
  trail.haveTarget = false
  trail.active = false

proc sample*(trail: CursorTrail, now: float64): TrailSample =
  if not trail.active:
    return
  let age = now - trail.started
  if age >= trail.duration:
    return
  let t = float32(max(0.0, age) / trail.duration)
  let progress = t * t * (3.0f - 2.0f * t)
  let cx = float32(trail.target.x) + float32(trail.target.w) * 0.5f
  let cy = float32(trail.target.y) + float32(trail.target.h) * 0.5f
  result = (trail.fromX + (cx - trail.fromX) * progress,
            trail.fromY + (cy - trail.fromY) * progress,
            (1.0f - t) * (1.0f - t))

proc track*(trail: var CursorTrail, target, clip: CursorRect, now: float64,
            durationMs, threshold: cint) =
  let previous = trail.target
  if not trail.haveTarget or clip != trail.clip or durationMs <= 0:
    trail.active = false
  elif target.x != previous.x or target.y != previous.y:
    let dx = abs(target.x - previous.x)
    let dy = abs(target.y - previous.y)
    # A wide glyph followed by a narrow glyph is still only one step.
    if dx >= max(1.cint, max(target.w, previous.w)) * threshold or
        dy >= max(1.cint, max(target.h, previous.h)) * threshold:
      let tail = trail.sample(now)
      trail.fromX = if tail.opacity > 0.0f: tail.x else: float32(previous.x) + float32(previous.w) * 0.5f
      trail.fromY = if tail.opacity > 0.0f: tail.y else: float32(previous.y) + float32(previous.h) * 0.5f
      trail.started = now
      trail.duration = float64(durationMs) / 1000.0
      trail.active = true
    else:
      trail.active = false
  trail.target = target
  trail.clip = clip
  trail.haveTarget = true
