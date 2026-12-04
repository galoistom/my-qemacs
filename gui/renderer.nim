import std/[os, math]
when defined(linux):
  import std/[osproc, strutils]
import raylib_ffi, qe_ffi

const
  DraculaBg = RlColor(r: 0x28'u8, g: 0x2a'u8, b: 0x36'u8, a: 255'u8)
  DefaultFontSize = 15 # logical pixels for the default 12pt QEmacs style

type
  FontSlot* = object
    rlFont*: RlFont
    isFallback*: bool
    ascent*: cint
    descent*: cint
    lineHeight*: cint
    topPad*: cint
    pixelSize*: cint
    style*: cint

  GuiRenderer* = object
    rt*: RlRenderTexture2D
    rtValid*: bool
    inTextureMode*: bool
    needsRedraw*: bool

    renderW*, renderH*: cint
    dpiScale*: float32
    fontScale*: float32
    fontSize: int

    clipX*, clipY*, clipW*, clipH*: cint
    clipActive*: bool

    cursorX*, cursorY*, cursorW*, cursorH*: cint
    cursorVisible*: bool
    lastInputTime*: float64
    bellFlashUntil*: float64

    fontPathRegular*: string
    fontPathItalic*: string
    codepoints*: seq[cint]
    scratchCodepoints*: seq[cint]
    clipboardBuf*: string

var gRenderer*: GuiRenderer

proc argbToRlColor*(argb: uint32): RlColor {.inline.} =
  if argb == 0'u32:
    return DraculaBg
  # Note: QEmacs shell/ANSI truecolor uses QERGB25 (alpha = 1), so treat all nonzero colors as opaque.
  RlColor(
    r: uint8((argb shr 16) and 0xFF'u32),
    g: uint8((argb shr 8) and 0xFF'u32),
    b: uint8(argb and 0xFF'u32),
    a: 255'u8
  )

const ExtraCodepoints = [
  # Curated punctuation, arrows, math, and replacement glyph present in Cascadia Mono
  0x00B7'i32, 0x00D7'i32, 0x00F7'i32,                         # middle dot, times, div
  0x2013'i32, 0x2014'i32, 0x2018'i32, 0x2019'i32,             # en/em dash, single quotes
  0x201C'i32, 0x201D'i32, 0x2022'i32, 0x2026'i32,             # double quotes, bullet, ellipsis
  0x2190'i32, 0x2191'i32, 0x2192'i32, 0x2193'i32,             # arrows
  0x2260'i32, 0x2264'i32, 0x2265'i32,                         # !=, <=, >=
  0x2500'i32, 0x2502'i32, 0x250C'i32, 0x2510'i32,             # box drawing
  0x2514'i32, 0x2518'i32, 0x251C'i32, 0x2524'i32,
  0x252C'i32, 0x2534'i32, 0x253C'i32,
  0xFFFD'i32
]

proc buildCodepointList(): seq[cint] =
  result = @[]
  for cp in 0x0020'i32 .. 0x007E'i32: result.add(cp.cint) # Basic ASCII
  for cp in 0x00A1'i32 .. 0x00FF'i32:
    if cp != 0x00AD'i32: result.add(cp.cint)                # Latin-1 printable
  for cp in ExtraCodepoints:
    result.add(cp.cint)

proc isSupportedCodepoint(cp: uint32): bool {.inline.} =
  if cp >= 0x0020'u32 and cp <= 0x007E'u32:
    return true
  if cp >= 0x00A1'u32 and cp <= 0x00FF'u32 and cp != 0x00AD'u32:
    return true
  for e in ExtraCodepoints:
    if cp == uint32(e):
      return true
  return false

proc firstExistingFont(paths: openArray[string]): string =
  for path in paths:
    if fileExists(path):
      return path

when defined(linux):
  proc matchSystemFont(pattern: string): string =
    try:
      # Let Fontconfig rank matches; even some monospace fonts lack a
      # spacing property. Skip formats Raylib cannot load directly.
      let matches = execProcess("fc-match",
        args = ["-s", "-f", "%{file}\n", pattern & ":scalable=true:spacing=100"],
        options = {poUsePath})
      for path in matches.splitLines():
        if splitFile(path).ext.toLowerAscii() in [".ttf", ".otf"] and fileExists(path):
          return path
    except OSError:
      discard  # fontconfig is optional; the built-in font still works

proc findEditorFonts*(r: var GuiRenderer) =
  r.fontPathRegular = firstExistingFont(["CascadiaMono.ttf", "CascadiaCode.ttf"])
  r.fontPathItalic = firstExistingFont(["CascadiaMonoItalic.ttf", "CascadiaCodeItalic.ttf"])

  when defined(macosx):
    let home = getHomeDir()
    if r.fontPathRegular.len == 0:
      r.fontPathRegular = firstExistingFont([
        home / "Library/Fonts/CascadiaMono.ttf",
        "/Library/Fonts/CascadiaMono.ttf",
        home / "Library/Fonts/CascadiaCode.ttf",
        "/Library/Fonts/CascadiaCode.ttf",
        "/System/Library/Fonts/Monaco.ttf",
        "/System/Library/Fonts/Supplemental/Andale Mono.ttf",
      ])
    if r.fontPathItalic.len == 0 and splitFile(r.fontPathRegular).name in ["CascadiaMono", "CascadiaCode"]:
      let regular = splitFile(r.fontPathRegular)
      r.fontPathItalic = firstExistingFont([regular.dir / (regular.name & "Italic" & regular.ext)])
  elif defined(linux):
    if r.fontPathRegular.len == 0:
      r.fontPathRegular = matchSystemFont("Cascadia Mono,monospace:style=Regular")
    if r.fontPathItalic.len == 0 and r.fontPathRegular.len > 0:
      let regular = splitFile(r.fontPathRegular)
      if regular.dir.len > 0:
        r.fontPathItalic = matchSystemFont("Cascadia Mono,monospace:slant=italic")

  if r.fontPathItalic.len == 0:
    r.fontPathItalic = r.fontPathRegular

proc applyScissorInTexture(r: var GuiRenderer) =
  if not r.inTextureMode:
    return
  rlDrawRenderBatchActive()
  if r.clipActive:
    var x = max(0.cint, r.clipX)
    var y = max(0.cint, r.clipY)
    var x2 = min(r.renderW, r.clipX + r.clipW)
    var y2 = min(r.renderH, r.clipY + r.clipH)
    var w = max(0.cint, x2 - x)
    var h = max(0.cint, y2 - y)
    rlEnableScissorTest()
    # OpenGL FBO scissor origin is bottom-left
    rlScissor(x, r.renderH - (y + h), w, h)
  else:
    rlDisableScissorTest()

proc ensureTextureMode*(r: var GuiRenderer) =
  if not r.rtValid:
    return
  if not r.inTextureMode:
    beginTextureMode(r.rt)
    r.inTextureMode = true
    r.applyScissorInTexture()

proc endTextureModeIfActive*(r: var GuiRenderer) =
  if r.inTextureMode:
    rlDrawRenderBatchActive()
    rlDisableScissorTest()
    endTextureMode()
    r.inTextureMode = false

proc recreateRenderTexture*(r: var GuiRenderer, w, h: cint) =
  r.endTextureModeIfActive()
  if r.rtValid:
    unloadRenderTexture(r.rt)
    r.rtValid = false
  if w <= 0 or h <= 0:
    return
  r.renderW = w
  r.renderH = h
  r.rt = loadRenderTexture(w, h)
  r.rtValid = isRenderTextureValid(r.rt)
  if r.rtValid:
    setTextureFilter(r.rt.texture, TEXTURE_FILTER_POINT)
    r.clipX = 0
    r.clipY = 0
    r.clipW = w
    r.clipH = h
    r.clipActive = false
    beginTextureMode(r.rt)
    clearBackground(DraculaBg)
    endTextureMode()
    r.needsRedraw = true

proc prepareCodepoints(r: var GuiRenderer, src: ptr uint32, count: cint): cint =
  if count <= 0 or src == nil:
    return 0
  if r.scratchCodepoints.len < int(count):
    r.scratchCodepoints.setLen(int(count))
  let arr = cast[ptr UncheckedArray[uint32]](src)
  for i in 0 ..< int(count):
    let cp = arr[i]
    if isSupportedCodepoint(cp):
      r.scratchCodepoints[i] = cint(cp)
    else:
      r.scratchCodepoints[i] = cint('?')
  result = count

proc updateFontScale*(r: var GuiRenderer): bool =
  r.dpiScale = max(1.0f, getWindowScaleDPI().x)
  let scale = float32(r.fontSize) / 12.0f * r.dpiScale
  result = scale != r.fontScale
  r.fontScale = scale

proc zoomFont*(r: var GuiRenderer, qs: ptr QEmacsState, delta: int) =
  r.fontSize = if delta == 0: DefaultFontSize else: clamp(r.fontSize + delta, 8, 36)
  if r.updateFontScale():
    r.endTextureModeIfActive()
    qe_embed_invalidate_fonts(qs)
    qe_embed_refresh(qs)

# ---- QEDisplay C Callbacks ----

proc cbInit(userData: pointer, outW, outH: ptr cint): cint {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r.fontSize = DefaultFontSize
  discard r[].updateFontScale()
  r.codepoints = buildCodepointList()
  r[].findEditorFonts()

  let rw = getRenderWidth()
  let rh = getRenderHeight()
  r[].recreateRenderTexture(rw, rh)
  outW[] = rw
  outH[] = rh
  r.lastInputTime = getTime()
  return if r.rtValid: 0.cint else: -1.cint

proc cbClose(userData: pointer) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r[].endTextureModeIfActive()
  if r.rtValid:
    unloadRenderTexture(r.rt)
    r.rtValid = false

proc cbFlush(userData: pointer) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r[].endTextureModeIfActive()
  r.needsRedraw = true

proc cbInvalidate(userData: pointer) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  if not r.rtValid:
    return
  r[].ensureTextureMode()
  rlDrawRenderBatchActive()
  rlDisableScissorTest()
  clearBackground(DraculaBg)
  r[].applyScissorInTexture()
  r.needsRedraw = true

proc cbSetClip(userData: pointer, x, y, w, h: cint) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r.clipX = x
  r.clipY = y
  r.clipW = w
  r.clipH = h
  r.clipActive = true
  if r.inTextureMode:
    r[].applyScissorInTexture()

proc cbFillRect(userData: pointer, x, y, w, h: cint, argb: uint32) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  if w <= 0 or h <= 0:
    return
  r[].ensureTextureMode()
  drawRectangle(x, y, w, h, argbToRlColor(argb))
  r.needsRedraw = true

proc glyphAdvance(font: RlFont, cp: cint): cfloat =
  let advance = getGlyphInfo(font, cp).advanceX
  if advance != 0:
    return cfloat(advance)
  return getGlyphAtlasRec(font, cp).width

proc textWidth(r: GuiRenderer, slot: ptr FontSlot, n: cint): cint =
  var width = 0.0f
  for i in 0 ..< int(n):
    width += glyphAdvance(slot.rlFont, r.scratchCodepoints[i])
  return cint(round(width * cfloat(slot.pixelSize) / cfloat(slot.rlFont.baseSize)))

proc cbOpenFont(userData: pointer, style, size: cint, outAscent, outDescent: ptr cint): pointer {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  if (style and QE_EMBED_FONT_FALLBACK_MASK) != 0:
    return nil

  let baseSize = if size > 0: size else: 12.cint
  let pxSize = max(8.cint, cint(round(float32(baseSize) * r.fontScale)))

  let useItalic = (style and QE_EMBED_FONT_ITALIC) != 0
  let fontPath = if useItalic: r.fontPathItalic else: r.fontPathRegular

  let defaultFont = getFontDefault()
  var rlFont: RlFont
  for path in [fontPath, r.fontPathRegular]:
    if path.len == 0:
      continue
    rlFont = loadFontEx(path.cstring, pxSize, addr r.codepoints[0], cint(r.codepoints.len))
    if isFontValid(rlFont) and rlFont.texture.id != 0 and rlFont.texture.id != defaultFont.texture.id:
      break
    if path == r.fontPathRegular:
      break
  let isFallback = not isFontValid(rlFont) or rlFont.texture.id == 0 or
                   rlFont.texture.id == defaultFont.texture.id
  if isFallback:
    rlFont = defaultFont
  if not isFontValid(rlFont) or rlFont.baseSize <= 0 or rlFont.texture.id == 0:
    return nil
  setTextureFilter(rlFont.texture, TEXTURE_FILTER_POINT)

  # Add slight vertical breathing room (1.20x) centered around the glyph box
  let lineH = max(pxSize, cint(round(float32(pxSize) * 1.20f)))
  let topPad = (lineH - pxSize) div 2
  let ascent = cint(round(float32(pxSize) * 0.80f)) + topPad
  let descent = max(1.cint, lineH - ascent)

  let slot = cast[ptr FontSlot](alloc0(sizeof(FontSlot)))
  slot.rlFont = rlFont
  slot.isFallback = isFallback
  slot.ascent = ascent
  slot.descent = descent
  slot.lineHeight = lineH
  slot.topPad = topPad
  slot.pixelSize = pxSize
  slot.style = style

  outAscent[] = ascent
  outDescent[] = descent
  return slot

proc cbCloseFont(userData: pointer, fontHandle: pointer) {.cdecl.} =
  if fontHandle != nil:
    let slot = cast[ptr FontSlot](fontHandle)
    if not slot.isFallback and isFontValid(slot.rlFont):
      unloadFont(slot.rlFont)
    dealloc(slot)

proc cbTextMetrics(userData: pointer, fontHandle: pointer,
                   style, ascent, descent: cint,
                   codepoints: ptr uint32, len: cint,
                   outAscent, outDescent, outWidth: ptr cint) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  let slot = cast[ptr FontSlot](fontHandle)
  if slot == nil or len <= 0 or codepoints == nil:
    outAscent[] = ascent
    outDescent[] = descent
    outWidth[] = 0
    return

  outAscent[] = slot.ascent
  outDescent[] = slot.descent
  let n = r[].prepareCodepoints(codepoints, len)
  outWidth[] = r[].textWidth(slot, n)

proc cbDrawText(userData: pointer, fontHandle: pointer,
                style, ascent, descent: cint,
                x, yBaseline: cint,
                codepoints: ptr uint32, len: cint, argb: uint32) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  let slot = cast[ptr FontSlot](fontHandle)
  if slot == nil or len <= 0 or codepoints == nil:
    return

  r[].ensureTextureMode()
  let n = r[].prepareCodepoints(codepoints, len)
  let col = argbToRlColor(argb)
  let topY = yBaseline - slot.ascent + slot.topPad
  let fSize = cfloat(slot.pixelSize)

  drawTextCodepoints(slot.rlFont, addr r.scratchCodepoints[0], n,
                     RlVector2(x: cfloat(x), y: cfloat(topY)),
                     fSize, 0.0f, col)

  # Draw bold synthesis if needed? CascadiaMono bold isn't separate; keep crisp or underline/box:
  let decoMask = QE_EMBED_FONT_UNDERLINE or QE_EMBED_FONT_OVERLINE or
                 QE_EMBED_FONT_LINE_THROUGH or QE_EMBED_FONT_BOX
  if (style and decoMask) != 0:
    let w = r[].textWidth(slot, n)
    let thickness = max(1.cint, cint(round(r.dpiScale)))
    let y0 = yBaseline - slot.ascent
    let y1 = yBaseline + slot.descent
    if (style and QE_EMBED_FONT_UNDERLINE) != 0:
      drawRectangle(x, yBaseline + max(1.cint, slot.descent div 3), w, thickness, col)
    if (style and QE_EMBED_FONT_LINE_THROUGH) != 0:
      drawRectangle(x, yBaseline - (slot.ascent div 3), w, thickness, col)
    if (style and QE_EMBED_FONT_OVERLINE) != 0 or (style and QE_EMBED_FONT_BOX) != 0:
      drawRectangle(x, y0, w, thickness, col)
    if (style and QE_EMBED_FONT_BOX) != 0:
      drawRectangle(x, y1 - thickness, w, thickness, col)
      drawRectangle(x, y0, thickness, y1 - y0, col)
      drawRectangle(x + max(0.cint, w - thickness), y0, thickness, y1 - y0, col)

  r.needsRedraw = true

proc cbCursorAt(userData: pointer, x, y, w, h: cint) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  var cx = x
  var cw = w
  if cw < 0:
    cx += cw
    cw = -cw
  if cw <= 0:
    cw = max(2.cint, cint(round(9.0f * r.dpiScale)))
  r.cursorX = cx
  r.cursorY = y
  r.cursorW = cw
  r.cursorH = max(1.cint, h)
  r.cursorVisible = true
  r.needsRedraw = true

proc cbSoundBell(userData: pointer) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r.bellFlashUntil = getTime() + 0.08
  r.needsRedraw = true

proc cbSetClipboard(userData: pointer, utf8Text: cstring) {.cdecl.} =
  if utf8Text != nil:
    setClipboardText(utf8Text)

proc cbGetClipboard(userData: pointer): cstring {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  let txt = getClipboardText()
  if txt == nil:
    r.clipboardBuf = ""
  else:
    r.clipboardBuf = $txt
  return r.clipboardBuf.cstring

proc makeCallbacks*(r: var GuiRenderer): QEEmbedDisplayCallbacks =
  result = QEEmbedDisplayCallbacks(
    user_data: addr r,
    on_init: cbInit,
    on_close: cbClose,
    on_flush: cbFlush,
    on_invalidate: cbInvalidate,
    on_set_clip: cbSetClip,
    on_fill_rect: cbFillRect,
    on_open_font: cbOpenFont,
    on_close_font: cbCloseFont,
    on_text_metrics: cbTextMetrics,
    on_draw_text: cbDrawText,
    on_cursor_at: cbCursorAt,
    on_sound_bell: cbSoundBell,
    on_set_clipboard: cbSetClipboard,
    on_get_clipboard: cbGetClipboard,
  )

proc presentFrame*(r: var GuiRenderer) =
  r.endTextureModeIfActive()
  let sw = getScreenWidth()
  let sh = getScreenHeight()
  let now = getTime()

  beginDrawing()
  clearBackground(DraculaBg)

  if r.rtValid:
    let src = RlRectangle(
      x: 0.0f, y: 0.0f,
      width: cfloat(r.rt.texture.width),
      height: -cfloat(r.rt.texture.height)
    )
    let dst = RlRectangle(
      x: 0.0f, y: 0.0f,
      width: cfloat(sw),
      height: cfloat(sh)
    )
    drawTexturePro(r.rt.texture, src, dst, RlVector2(x: 0.0f, y: 0.0f), 0.0f,
                   RlColor(r: 255'u8, g: 255'u8, b: 255'u8, a: 255'u8))

  if r.cursorVisible:
    let scale = if r.dpiScale > 0.0f: r.dpiScale else: 1.0f
    let cx = cint(round(cfloat(r.cursorX) / scale))
    let cy = cint(round(cfloat(r.cursorY) / scale))
    let cw = max(2.cint, cint(round(cfloat(r.cursorW) / scale)))
    let ch = max(2.cint, cint(round(cfloat(r.cursorH) / scale)))

    let focused = isWindowFocused()
    let idle = now - r.lastInputTime
    let blinkOn = (not focused) or (idle < 0.6) or (int((idle - 0.6) * 2.0) mod 2 == 0)
    if focused:
      if blinkOn:
        drawRectangle(cx, cy, cw, ch, RlColor(r: 0x50'u8, g: 0xfa'u8, b: 0x7b'u8, a: 95'u8))
        drawRectangleLines(cx, cy, cw, ch, RlColor(r: 0x50'u8, g: 0xfa'u8, b: 0x7b'u8, a: 220'u8))
    else:
      drawRectangleLines(cx, cy, cw, ch, RlColor(r: 0x62'u8, g: 0x72'u8, b: 0xa4'u8, a: 200'u8))

  if now < r.bellFlashUntil:
    drawRectangle(0, 0, sw, sh, RlColor(r: 0xff'u8, g: 0x55'u8, b: 0x55'u8, a: 32'u8))

  endDrawing()
  r.needsRedraw = false
