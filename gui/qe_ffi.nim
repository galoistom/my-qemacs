{.pragma: qeImport, header: "qe_embed.h".}

type
  QEmacsState* {.importc: "QEmacsState", qeImport.} = object

  QEEmbedSpecialKey* {.importc: "QEEmbedSpecialKey", qeImport, size: sizeof(cint).} = enum
    QE_EMBED_KEY_NONE = 0
    QE_EMBED_KEY_BACKSPACE
    QE_EMBED_KEY_TAB
    QE_EMBED_KEY_RET
    QE_EMBED_KEY_ESC
    QE_EMBED_KEY_HOME
    QE_EMBED_KEY_INSERT
    QE_EMBED_KEY_DELETE
    QE_EMBED_KEY_END
    QE_EMBED_KEY_PAGEUP
    QE_EMBED_KEY_PAGEDOWN
    QE_EMBED_KEY_UP
    QE_EMBED_KEY_DOWN
    QE_EMBED_KEY_RIGHT
    QE_EMBED_KEY_LEFT
    QE_EMBED_KEY_F1
    QE_EMBED_KEY_F2
    QE_EMBED_KEY_F3
    QE_EMBED_KEY_F4
    QE_EMBED_KEY_F5
    QE_EMBED_KEY_F6
    QE_EMBED_KEY_F7
    QE_EMBED_KEY_F8
    QE_EMBED_KEY_F9
    QE_EMBED_KEY_F10
    QE_EMBED_KEY_F11
    QE_EMBED_KEY_F12
    QE_EMBED_KEY_QUIT
    QE_EMBED_KEY_CLOSE
    QE_EMBED_KEY_EXIT

  QEEmbedDisplayCallbacks* {.importc: "QEEmbedDisplayCallbacks", qeImport, bycopy.} = object
    user_data*: pointer
    on_init*: proc(userData: pointer, outW, outH: ptr cint): cint {.cdecl.}
    on_close*: proc(userData: pointer) {.cdecl.}
    on_flush*: proc(userData: pointer) {.cdecl.}
    on_invalidate*: proc(userData: pointer) {.cdecl.}
    on_set_clip*: proc(userData: pointer, x, y, w, h: cint) {.cdecl.}
    on_fill_rect*: proc(userData: pointer, x, y, w, h: cint, argb: uint32) {.cdecl.}
    on_open_font*: proc(userData: pointer, style, size: cint, outAscent, outDescent: ptr cint): pointer {.cdecl.}
    on_close_font*: proc(userData: pointer, fontHandle: pointer) {.cdecl.}
    on_text_metrics*: proc(userData: pointer, fontHandle: pointer,
                           style, ascent, descent: cint,
                           codepoints: ptr uint32, len: cint,
                           outAscent, outDescent, outWidth: ptr cint) {.cdecl.}
    on_draw_text*: proc(userData: pointer, fontHandle: pointer,
                        style, ascent, descent: cint,
                        x, yBaseline: cint,
                        codepoints: ptr uint32, len: cint, argb: uint32) {.cdecl.}
    on_cursor_at*: proc(userData: pointer, x, y, w, h: cint) {.cdecl.}
    on_sound_bell*: proc(userData: pointer) {.cdecl.}
    on_set_clipboard*: proc(userData: pointer, utf8Text: cstring) {.cdecl.}
    on_get_clipboard*: proc(userData: pointer): cstring {.cdecl.}
    on_draw_picture*: proc(userData, id, pixels: pointer, width, height,
                           x, y, w, h, sx, sy, sw, sh: cint): cint {.cdecl.}
    on_release_picture*: proc(userData, id: pointer) {.cdecl.}

const
  QE_EMBED_FONT_FACE_REGULAR* = 0.cint
  QE_EMBED_FONT_FACE_ITALIC* = 1.cint
  QE_EMBED_FONT_FACE_ICONS* = 2.cint
  QE_EMBED_FONT_BOLD* = 0x0010.cint
  QE_EMBED_FONT_ITALIC* = 0x0020.cint
  QE_EMBED_FONT_UNDERLINE* = 0x0100.cint
  QE_EMBED_FONT_OVERLINE* = 0x0200.cint
  QE_EMBED_FONT_LINE_THROUGH* = 0x0400.cint
  QE_EMBED_FONT_BOX* = 0x0800.cint
  QE_EMBED_FONT_FALLBACK_MASK* = 0xff0000.cint

  QE_EMBED_MOD_SHIFT* = 1.cint
  QE_EMBED_MOD_META* = 2.cint
  QE_EMBED_MOD_CONTROL* = 4.cint
  QE_EMBED_MOD_COMMAND* = 8.cint

  QE_EMBED_MOUSE_PRESS* = 1.cint
  QE_EMBED_MOUSE_RELEASE* = 2.cint
  QE_EMBED_MOUSE_MOTION* = 3.cint

  QE_EMBED_BTN_LEFT* = 0x0001.cint
  QE_EMBED_BTN_MIDDLE* = 0x0002.cint
  QE_EMBED_BTN_RIGHT* = 0x0004.cint
  QE_EMBED_WHEEL_UP* = 0x0008.cint
  QE_EMBED_WHEEL_DOWN* = 0x0010.cint

proc qe_embed_start*(argc: cint, argv: cstringArray, cbs: ptr QEEmbedDisplayCallbacks): ptr QEmacsState {.importc, qeImport.}
proc qe_embed_stop*(qs: ptr QEmacsState) {.importc, qeImport.}
proc qe_embed_poll*(qs: ptr QEmacsState, maxDelayMs: cint): cint {.importc, qeImport.}
proc qe_embed_should_exit*(qs: ptr QEmacsState): cint {.importc, qeImport.}
proc qe_embed_resize*(qs: ptr QEmacsState, width, height: cint) {.importc, qeImport.}
proc qe_embed_refresh*(qs: ptr QEmacsState) {.importc, qeImport.}
proc qe_embed_check_active_file*(qs: ptr QEmacsState, focusGained: cint) {.importc, qeImport.}
proc qe_embed_invalidate_fonts*(qs: ptr QEmacsState) {.importc, qeImport.}
proc qe_embed_font_size*(): cint {.importc, qeImport.}
proc qe_embed_zoom_font*(steps: cint) {.importc, qeImport.}
proc qe_embed_font_file*(face: cint): cstring {.importc, qeImport.}
proc qe_embed_font_revision*(): cuint {.importc, qeImport.}
proc qe_embed_cursor_trail_ms*(): cint {.importc, qeImport.}
proc qe_embed_cursor_trail_threshold*(): cint {.importc, qeImport.}
proc qe_embed_cursor_opacity*(): cint {.importc, qeImport.}
proc qe_embed_send_char*(qs: ptr QEmacsState, codepoint: uint32, mods: cint) {.importc, qeImport.}
proc qe_embed_send_special_key*(qs: ptr QEmacsState, key: QEEmbedSpecialKey, mods: cint) {.importc, qeImport.}
proc qe_embed_send_mouse*(qs: ptr QEmacsState, evKind, x, y, button, mods: cint) {.importc, qeImport.}
proc qe_embed_cmd_copy*(qs: ptr QEmacsState) {.importc, qeImport.}
proc qe_embed_cmd_yank*(qs: ptr QEmacsState) {.importc, qeImport.}
