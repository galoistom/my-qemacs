import backend, qe_ffi
when not defined(qeSdl):
  import std/math
  import renderer

# On macOS, keep the left Command/Option swap: left Command and right
# Option are Meta; left Option and right Command are application shortcuts.
# On Linux both Alt keys are Meta, and Super is reserved for the desktop.

proc mapSpecialKey(k: cint): QEEmbedSpecialKey =
  case k
  of KEY_BACKSPACE: QE_EMBED_KEY_BACKSPACE
  of KEY_TAB:       QE_EMBED_KEY_TAB
  of KEY_ENTER, KEY_KP_ENTER: QE_EMBED_KEY_RET
  of KEY_ESCAPE:    QE_EMBED_KEY_ESC
  of KEY_HOME:      QE_EMBED_KEY_HOME
  of KEY_INSERT:    QE_EMBED_KEY_INSERT
  of KEY_DELETE:    QE_EMBED_KEY_DELETE
  of KEY_END:       QE_EMBED_KEY_END
  of KEY_PAGE_UP:   QE_EMBED_KEY_PAGEUP
  of KEY_PAGE_DOWN: QE_EMBED_KEY_PAGEDOWN
  of KEY_UP:        QE_EMBED_KEY_UP
  of KEY_DOWN:      QE_EMBED_KEY_DOWN
  of KEY_RIGHT:     QE_EMBED_KEY_RIGHT
  of KEY_LEFT:      QE_EMBED_KEY_LEFT
  of KEY_F1 .. KEY_F12:
    QEEmbedSpecialKey(ord(QE_EMBED_KEY_F1) + int(k - KEY_F1))
  else:
    QE_EMBED_KEY_NONE

proc mapUsKeyToChar*(k: cint, shift: bool): uint32 =
  if k >= KEY_A and k <= KEY_Z:
    let base = if shift: ord('A') else: ord('a')
    return uint32(base + int(k - KEY_A))
  if k >= KEY_ZERO and k <= KEY_NINE:
    const shiftedDigits = [')', '!', '@', '#', '$', '%', '^', '&', '*', '(']
    let idx = int(k - KEY_ZERO)
    return if shift: uint32(ord(shiftedDigits[idx])) else: uint32(ord('0') + idx)
  case k
  of KEY_SPACE:         uint32(ord(' '))
  of KEY_MINUS:         uint32(ord(if shift: '_' else: '-'))
  of KEY_EQUAL:         uint32(ord(if shift: '+' else: '='))
  of KEY_LEFT_BRACKET:  uint32(ord(if shift: '{' else: '['))
  of KEY_RIGHT_BRACKET: uint32(ord(if shift: '}' else: ']'))
  of KEY_BACKSLASH:     uint32(ord(if shift: '|' else: '\\'))
  of KEY_SEMICOLON:     uint32(ord(if shift: ':' else: ';'))
  of KEY_APOSTROPHE:    uint32(ord(if shift: '"' else: '\''))
  of KEY_COMMA:         uint32(ord(if shift: '<' else: ','))
  of KEY_PERIOD:        uint32(ord(if shift: '>' else: '.'))
  of KEY_SLASH:         uint32(ord(if shift: '?' else: '/'))
  of KEY_GRAVE:         uint32(ord(if shift: '~' else: '`'))
  else: 0'u32

proc isModifierOrUnusedKey(k: cint): bool =
  k == KEY_NULL or
  (k >= KEY_LEFT_SHIFT and k <= KEY_KB_MENU) or
  k == KEY_CAPS_LOCK or k == KEY_SCROLL_LOCK or k == KEY_NUM_LOCK or
  k == KEY_PRINT_SCREEN or k == KEY_PAUSE

proc isRepeatableSpecialKey(k: cint): bool =
  k == KEY_BACKSPACE or k == KEY_TAB or k == KEY_ENTER or k == KEY_KP_ENTER or
  k == KEY_DELETE or k == KEY_HOME or k == KEY_END or
  k == KEY_PAGE_UP or k == KEY_PAGE_DOWN or
  k == KEY_UP or k == KEY_DOWN or k == KEY_RIGHT or k == KEY_LEFT

const RepeatableExtraKeys = [
  KEY_SPACE, KEY_MINUS, KEY_EQUAL, KEY_LEFT_BRACKET, KEY_RIGHT_BRACKET,
  KEY_BACKSLASH, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_COMMA, KEY_PERIOD,
  KEY_SLASH, KEY_GRAVE,
  KEY_BACKSPACE, KEY_TAB, KEY_ENTER, KEY_KP_ENTER, KEY_DELETE,
  KEY_HOME, KEY_END, KEY_PAGE_UP, KEY_PAGE_DOWN,
  KEY_UP, KEY_DOWN, KEY_RIGHT, KEY_LEFT
]

proc dispatchKeyCode*(qs: ptr QEmacsState, k: cint,
                     shiftDown, ctrlDown, metaDown, cmdDown: bool,
                     qeMods: cint): bool =
  if isModifierOrUnusedKey(k):
    return false

  when not defined(macosx):
    if cmdDown: # Do not turn desktop Super shortcuts into editor input.
      return false

  when defined(macosx):
    if cmdDown and not ctrlDown and not metaDown:
      case k
      of KEY_ZERO:
        if shiftDown:
          return false
        # Dispatch the existing Mac reset chord through the bindable keymap.
        qe_embed_send_char(qs, uint32(ord('0')), QE_EMBED_MOD_CONTROL)
        return true
      of KEY_Q:
        qe_embed_send_special_key(qs, QE_EMBED_KEY_QUIT, 0)
        qe_embed_send_special_key(qs, QE_EMBED_KEY_EXIT, 0)
        return true
      of KEY_C:
        qe_embed_cmd_copy(qs)
        return true
      of KEY_V:
        qe_embed_cmd_yank(qs)
        return true
      else:
        return false

  let sk = mapSpecialKey(k)
  if sk != QE_EMBED_KEY_NONE:
    qe_embed_send_special_key(qs, sk, qeMods)
    return true

  if ctrlDown or metaDown:
    let ch = mapUsKeyToChar(k, shiftDown)
    if ch != 0'u32:
      qe_embed_send_char(qs, ch, qeMods)
      return true

  return false

when not defined(qeSdl):
  proc processInputs*(qs: ptr QEmacsState, r: var GuiRenderer): bool =
    var hadInput = false

    let shiftDown = isKeyDown(KEY_LEFT_SHIFT) or isKeyDown(KEY_RIGHT_SHIFT)
    let ctrlDown = isKeyDown(KEY_LEFT_CONTROL) or isKeyDown(KEY_RIGHT_CONTROL)
    let lAltDown = isKeyDown(KEY_LEFT_ALT)
    let rAltDown = isKeyDown(KEY_RIGHT_ALT)
    let lSuperDown = isKeyDown(KEY_LEFT_SUPER)
    let rSuperDown = isKeyDown(KEY_RIGHT_SUPER)

    when defined(macosx):
      let (metaDown, cmdDown) = (lSuperDown or rAltDown, lAltDown or rSuperDown)
    else:
      let (metaDown, cmdDown) = (lAltDown or rAltDown, lSuperDown or rSuperDown)

    var qeMods: cint = 0
    if shiftDown: qeMods = qeMods or QE_EMBED_MOD_SHIFT
    if ctrlDown:  qeMods = qeMods or QE_EMBED_MOD_CONTROL
    if metaDown:  qeMods = qeMods or QE_EMBED_MOD_META

    # 1. Process physical / modified / special keys pressed this frame
    var pressedInFrame: array[16, cint]
    var pressedCount = 0
    while true:
      let k = getKeyPressed()
      if k == 0:
        break
      if pressedCount < pressedInFrame.len:
        pressedInFrame[pressedCount] = k
        pressedCount += 1
      if dispatchKeyCode(qs, k, shiftDown, ctrlDown, metaDown, cmdDown, qeMods):
        hadInput = true

    # 2. Handle key repeat for special keys or modified shortcuts (C-n, C-p, M-f, Backspace, etc.)
    template checkRepeat(k: cint) =
      if isKeyPressedRepeat(k):
        var alreadySeen = false
        for i in 0 ..< pressedCount:
          if pressedInFrame[i] == k:
            alreadySeen = true
            break
        if not alreadySeen:
          if ctrlDown or metaDown or cmdDown or isRepeatableSpecialKey(k):
            if dispatchKeyCode(qs, k, shiftDown, ctrlDown, metaDown, cmdDown, qeMods):
              hadInput = true

    if ctrlDown or metaDown:
      for k in KEY_A .. KEY_Z:
        checkRepeat(k)
      for k in KEY_ZERO .. KEY_NINE:
        checkRepeat(k)
    for k in RepeatableExtraKeys:
      checkRepeat(k)

    # 3. Raylib queues committed Unicode separately from physical keys. A
    # modifier sampled now can belong to a later key, not to an IME commit.
    # Keep the ASCII guard for shortcuts synthesized above, but never drop a
    # non-ASCII text event (CJK, dead keys, etc.) based on that later state.
    while true:
      let ch = getCharPressed()
      if ch == 0:
        break
      if ch >= 0x80 or (not ctrlDown and not metaDown and not cmdDown):
        qe_embed_send_char(qs, uint32(ch), 0)
        hadInput = true

    # 4. Mouse events (converted to physical render pixel coordinates)
    let mpos = getMousePosition()
    let scale = if r.dpiScale > 0.0f: r.dpiScale else: 1.0f
    let mx = cint(round(mpos.x * scale))
    let my = cint(round(mpos.y * scale))

    const mouseMap = [
      (MOUSE_BUTTON_LEFT, QE_EMBED_BTN_LEFT),
      (MOUSE_BUTTON_MIDDLE, QE_EMBED_BTN_MIDDLE),
      (MOUSE_BUTTON_RIGHT, QE_EMBED_BTN_RIGHT),
    ]
    for (rlBtn, qeBtn) in mouseMap:
      if isMouseButtonPressed(rlBtn):
        qe_embed_send_mouse(qs, QE_EMBED_MOUSE_PRESS, mx, my, qeBtn, qeMods)
        hadInput = true
      if isMouseButtonReleased(rlBtn):
        qe_embed_send_mouse(qs, QE_EMBED_MOUSE_RELEASE, mx, my, qeBtn, qeMods)
        hadInput = true

    let delta = getMouseDelta()
    if (delta.x != 0.0f or delta.y != 0.0f) and isMouseButtonDown(MOUSE_BUTTON_LEFT):
      qe_embed_send_mouse(qs, QE_EMBED_MOUSE_MOTION, mx, my, 0, qeMods)
      hadInput = true

    let wheel = getMouseWheelMove()
    if wheel != 0.0f:
      let steps = max(1, int(abs(round(wheel))))
      if ctrlDown and not cmdDown and not metaDown:
        qe_embed_zoom_font(cint(if wheel > 0.0f: steps else: -steps))
      else:
        let btn = if wheel > 0.0f: QE_EMBED_WHEEL_UP else: QE_EMBED_WHEEL_DOWN
        for _ in 0 ..< steps:
          qe_embed_send_mouse(qs, QE_EMBED_MOUSE_PRESS, mx, my, btn, qeMods)
      hadInput = true

    if hadInput:
      r.lastInputTime = getTime()
      r.needsRedraw = true
    return hadInput
