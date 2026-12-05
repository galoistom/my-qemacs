## SDL events stay ordered: key events resolve editor chords, text events
## carry committed UTF-8, and preedit is drawn without touching the buffer.
import std/[math, unicode]
import backend, qe_ffi, renderer, keymap

type Modifiers = tuple[shift, ctrl, meta, cmd: bool, qe: cint]

proc modifiers(mods: uint16): Modifiers =
  let leftAlt = (mods and SDL_KMOD_LALT) != 0
  let rightAlt = (mods and SDL_KMOD_RALT) != 0
  let leftGui = (mods and SDL_KMOD_LGUI) != 0
  let rightGui = (mods and SDL_KMOD_RGUI) != 0
  result.shift = (mods and SDL_KMOD_SHIFT) != 0
  result.ctrl = (mods and SDL_KMOD_CTRL) != 0
  when defined(macosx):
    result.meta = leftGui or rightAlt
    result.cmd = leftAlt or rightGui
  else:
    result.meta = leftAlt or rightAlt
    result.cmd = leftGui or rightGui
    if (mods and SDL_KMOD_MODE) != 0: # AltGr produces text, not an editor chord.
      result.meta = false
      result.ctrl = false
  if result.shift: result.qe = result.qe or QE_EMBED_MOD_SHIFT
  if result.ctrl: result.qe = result.qe or QE_EMBED_MOD_CONTROL
  if result.meta: result.qe = result.qe or QE_EMBED_MOD_META

proc physicalKey(scan: cint): cint =
  # SDL scancodes follow USB HID positions; translate to the editor shortcut
  # table's US key codes. Text input is independent of these positions.
  case scan
  of 4 .. 29: KEY_A + scan - 4
  of 30 .. 38: KEY_ZERO + scan - 29
  of 39: KEY_ZERO
  of 40: KEY_ENTER
  of 41: KEY_ESCAPE
  of 42: KEY_BACKSPACE
  of 43: KEY_TAB
  of 44: KEY_SPACE
  of 45: KEY_MINUS
  of 46: KEY_EQUAL
  of 47: KEY_LEFT_BRACKET
  of 48: KEY_RIGHT_BRACKET
  of 49, 100: KEY_BACKSLASH
  of 51: KEY_SEMICOLON
  of 52: KEY_APOSTROPHE
  of 53: KEY_GRAVE
  of 54: KEY_COMMA
  of 55: KEY_PERIOD
  of 56: KEY_SLASH
  of 58 .. 69: KEY_F1 + scan - 58
  of 73: KEY_INSERT
  of 74: KEY_HOME
  of 75: KEY_PAGE_UP
  of 76: KEY_DELETE
  of 77: KEY_END
  of 78: KEY_PAGE_DOWN
  of 79: KEY_RIGHT
  of 80: KEY_LEFT
  of 81: KEY_DOWN
  of 82: KEY_UP
  of 88: KEY_KP_ENTER
  else: KEY_NULL

proc mousePos(x, y: cfloat): tuple[x, y: cint] =
  let density = pixelDensity()
  (cint(round(x * density)), cint(round(y * density)))

var currentMods: uint16

proc cancelPreedit(r: var GuiRenderer) =
  if r.preedit.len != 0:
    cancelComposition()
    r.preedit.setLen(0)

proc processInputs*(qs: ptr QEmacsState, r: var GuiRenderer): bool =
  var ev: SdlEvent
  var chordAscii: uint32
  while qe_embed_should_exit(qs) == 0 and SDL_PollEvent(addr ev):
    let kind = ev.kind
    if kind == SDL_EVENT_QUIT or kind == SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      closePending = true
    elif kind == SDL_EVENT_WINDOW_FOCUS_LOST:
      r.cancelPreedit()
      currentMods = 0
    elif kind == SDL_EVENT_RENDER_DEVICE_RESET:
      renderResetPending = true
      deviceResetPending = true
    elif kind == SDL_EVENT_RENDER_TARGETS_RESET:
      renderResetPending = true
    elif kind == SDL_EVENT_TEXT_EDITING:
      r.preedit = if ev.edit.text == nil: "" else: $ev.edit.text
      r.preeditCursor = ev.edit.start
      chordAscii = 0
      result = true
    elif kind == SDL_EVENT_TEXT_INPUT:
      if ev.text.text != nil:
        let text = $ev.text.text
        # Some drivers produce both an Alt+letter key and its matching ASCII
        # text. Deduplicate only that exact chord, never a Unicode commit.
        if r.preedit.len != 0 or text.len != 1 or uint32(text[0]) != chordAscii:
          for rune in text.runes:
            qe_embed_send_char(qs, uint32(rune), 0)
        r.preedit.setLen(0)
        result = true
      chordAscii = 0
    elif kind == SDL_EVENT_KEY_UP:
      currentMods = ev.key.mods
    elif kind == SDL_EVENT_KEY_DOWN:
      chordAscii = 0
      currentMods = ev.key.mods
      let k = physicalKey(ev.key.scancode)
      let m = modifiers(currentMods)
      # Cursor movement/Enter belong to a composition while it is active.
      if k != KEY_NULL and (r.preedit.len == 0 or m.ctrl or m.meta or m.cmd):
        if m.ctrl or m.meta or m.cmd:
          r.cancelPreedit()
        if dispatchKeyCode(qs, k, m.shift, m.ctrl, m.meta, m.cmd, m.qe):
          if (m.ctrl or m.meta) and r.preedit.len == 0:
            chordAscii = mapUsKeyToChar(k, m.shift)
          result = true
    elif kind == SDL_EVENT_MOUSE_BUTTON_DOWN or kind == SDL_EVENT_MOUSE_BUTTON_UP:
      let btn = ev.button.button
      let (x, y) = mousePos(ev.button.x, ev.button.y)
      let button = if btn == SDL_BUTTON_LEFT: QE_EMBED_BTN_LEFT
                   elif btn == SDL_BUTTON_MIDDLE: QE_EMBED_BTN_MIDDLE
                   elif btn == SDL_BUTTON_RIGHT: QE_EMBED_BTN_RIGHT
                   else: 0.cint
      if button != 0:
        if kind == SDL_EVENT_MOUSE_BUTTON_DOWN:
          r.cancelPreedit()
        qe_embed_send_mouse(qs, (if kind == SDL_EVENT_MOUSE_BUTTON_DOWN: QE_EMBED_MOUSE_PRESS else: QE_EMBED_MOUSE_RELEASE),
                            x, y, button, modifiers(currentMods).qe)
        result = true
    elif kind == SDL_EVENT_MOUSE_MOTION and (ev.motion.state and SDL_BUTTON_LMASK) != 0:
      let (x, y) = mousePos(ev.motion.x, ev.motion.y)
      qe_embed_send_mouse(qs, QE_EMBED_MOUSE_MOTION, x, y, 0, modifiers(currentMods).qe)
      result = true
    elif kind == SDL_EVENT_MOUSE_WHEEL and ev.wheel.y != 0:
      let m = modifiers(currentMods)
      let wheel = if ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED: -ev.wheel.y else: ev.wheel.y
      let steps = max(1, int(abs(round(wheel))))
      if m.ctrl and not m.cmd and not m.meta:
        qe_embed_zoom_font(cint(if wheel > 0: steps else: -steps))
      else:
        let (x, y) = mousePos(ev.wheel.mouse_x, ev.wheel.mouse_y)
        let button = if wheel > 0: QE_EMBED_WHEEL_UP else: QE_EMBED_WHEEL_DOWN
        for _ in 0 ..< steps:
          qe_embed_send_mouse(qs, QE_EMBED_MOUSE_PRESS, x, y, button, m.qe)
      result = true
  if result:
    r.lastInputTime = getTime()
    r.needsRedraw = true
