import ../../gui/cursor_trail

let pane: CursorRect = (0.cint, 0.cint, 800.cint, 400.cint)
let otherPane: CursorRect = (0.cint, 400.cint, 800.cint, 400.cint)
let first: CursorRect = (0.cint, 0.cint, 10.cint, 20.cint)
let near: CursorRect = (10.cint, 0.cint, 10.cint, 20.cint)
let far: CursorRect = (110.cint, 0.cint, 10.cint, 20.cint)
var trail: CursorTrail

trail.track(first, pane, 0, 200, 2)
doAssert trail.sample(0).opacity == 0
trail.track(near, pane, 0.1, 200, 2)
doAssert trail.sample(0.1).opacity == 0
trail.track(far, pane, 1, 200, 2)
let start = trail.sample(1)
let middle = trail.sample(1.1)
doAssert start.x == 15 and start.y == 10 and start.opacity == 1
doAssert abs(middle.x - 65) < 0.001 and abs(middle.opacity - 0.25) < 0.001
# Repaint at the same cell must not postpone expiry.
trail.track(far, pane, 1.15, 200, 2)
doAssert trail.sample(1.21).opacity == 0
# Moving between pane clip rectangles never leaves a trail.
trail.track(near, otherPane, 2, 200, 2)
doAssert trail.sample(2).opacity == 0
trail.track(far, otherPane, 3, 0, 2)
doAssert trail.sample(3).opacity == 0
trail.track(first, otherPane, 4, 200, 2)
doAssert trail.sample(4).opacity > 0
trail.cancel()
doAssert trail.sample(4).opacity == 0
let wide: CursorRect = (0.cint, 0.cint, 20.cint, 20.cint)
let afterWide: CursorRect = (20.cint, 0.cint, 10.cint, 20.cint)
trail.track(wide, pane, 5, 200, 2)
trail.track(afterWide, pane, 5.1, 200, 2)
doAssert trail.sample(5.1).opacity == 0

echo "PASS cursor trail start, threshold, interpolation, expiry, pane changes and disable"
