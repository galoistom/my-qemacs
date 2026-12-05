import std/[os, math, tables]
when defined(linux):
  import std/[osproc, strutils]
when defined(qeSdl):
  import std/unicode
import backend, qe_ffi, font_raster, cursor_trail

const
  DraculaBg = RlColor(r: 0x28'u8, g: 0x2a'u8, b: 0x36'u8, a: 255'u8)
  EditorClear = RlColor(r: DraculaBg.r, g: DraculaBg.g, b: DraculaBg.b, a: 0)
when not defined(qeSdl):
  const CursorFragmentShader = """#version 330
in vec2 fragTexCoord;
in vec4 fragColor;
uniform sampler2D texture0;
out vec4 finalColor;
void main() {
    float ink = texture(texture0, fragTexCoord).a;
    finalColor = vec4(mix(vec3(1.0), vec3(0.10), ink), fragColor.a);
}
"""

type
  FontSlot* = object
    raster: RasterFont
    rlFont: RlFont
    isFallback: bool
    ascent, descent, topPad, pixelSize: cint

  GuiRenderer* = object
    rt*: RlRenderTexture2D
    rtValid*: bool
    inTextureMode*: bool
    writingInk: bool
    when defined(qeSdl):
      preedit*: string
      preeditCursor*: cint
      preeditFont: RasterFont
      preeditSize: cint
    else:
      cursorShader: RlShader
    needsRedraw*: bool

    renderW*, renderH*: cint
    dpiScale*: float32
    fontScale*: float32
    fontSize: int
    fontRevision: cuint

    clipX*, clipY*, clipW*, clipH*: cint
    clipActive*: bool

    cursorX*, cursorY*, cursorW*, cursorH*: cint
    cursorVisible*: bool
    trail: CursorTrail
    lastInputTime*: float64
    pictures: Table[pointer, RlTexture2D]

    fontPathRegular*: string
    fontPathItalic*: string
    fontPathIcons*: string
    cjkFont: FontFaceSpec
    warnIconWithoutPrimary: bool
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

  proc matchCjkFont(): FontFaceSpec =
    try:
      # Collections store several regional faces in the same file.
      let match = execProcess("fc-match", args = ["-f", "%{file}\n%{index}\n",
        "Sarasa Mono SC,Noto Sans Mono CJK SC,Noto Sans CJK SC,sans-serif:" &
        "lang=zh-cn:charset=4e2d 6587:scalable=true"], options = {poUsePath}).splitLines()
      if match.len >= 2 and fileExists(match[0]):
        result = FontFaceSpec(path: match[0], index: clong(parseInt(match[1])))
    except OSError, ValueError:
      discard

proc usableFont(path, setting: string): string =
  if path.len > 0:
    let expanded = expandTilde(path)
    if isScalableFontFile(expanded):
      return expanded
    stderr.writeLine("qegui: " & setting & ": cannot load " & path & "; using automatic font selection")

proc configuredFont(face: cint, setting: string): string =
  let path = qe_embed_font_file(face)
  if path != nil:
    result = usableFont($path, setting)

proc findEditorFonts*(r: var GuiRenderer) =
  when defined(linux):
    r.cjkFont = matchCjkFont()
  r.fontPathRegular = configuredFont(QE_EMBED_FONT_FACE_REGULAR, "gui-font-file")
  r.fontPathItalic = configuredFont(QE_EMBED_FONT_FACE_ITALIC, "gui-italic-font-file")
  let customRegular = r.fontPathRegular.len > 0
  if not customRegular:
    r.fontPathRegular = firstExistingFont(["CascadiaMono.ttf", "CascadiaCode.ttf"])
    if r.fontPathItalic.len == 0:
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
    if not customRegular and r.fontPathItalic.len == 0 and
        splitFile(r.fontPathRegular).name in ["CascadiaMono", "CascadiaCode"]:
      let regular = splitFile(r.fontPathRegular)
      r.fontPathItalic = firstExistingFont([regular.dir / (regular.name & "Italic" & regular.ext)])
  elif defined(linux):
    if r.fontPathRegular.len == 0:
      r.fontPathRegular = matchSystemFont("Cascadia Mono,monospace:style=Regular")
    if not customRegular and r.fontPathItalic.len == 0 and r.fontPathRegular.len > 0:
      let regular = splitFile(r.fontPathRegular)
      if regular.dir.len > 0:
        r.fontPathItalic = matchSystemFont("Cascadia Mono,monospace:slant=italic")

  if r.fontPathItalic.len == 0:
    r.fontPathItalic = r.fontPathRegular

  let iconPath = qe_embed_font_file(QE_EMBED_FONT_FACE_ICONS)
  if iconPath != nil and iconPath[0] != '\0':
    r.fontPathIcons = usableFont($iconPath, "gui-icon-font-file")
  else:
    r.fontPathIcons = usableFont(getEnv("QEGUI_ICON_FONT"), "QEGUI_ICON_FONT")
  r.warnIconWithoutPrimary = r.fontPathIcons.len > 0
  if r.fontPathIcons.len == 0:
    const iconNames = ["SymbolsNerdFontMono-Regular.ttf", "CascadiaMonoNF.ttf",
                      "HackNerdFontMono-Regular.ttf"]
    r.fontPathIcons = firstExistingFont(iconNames)
    when defined(macosx):
      for dir in [getHomeDir() / "Library/Fonts", "/Library/Fonts"]:
        for name in iconNames:
          if r.fontPathIcons.len == 0 and fileExists(dir / name):
            r.fontPathIcons = dir / name
    elif defined(linux):
      # Fontconfig returns a fallback even when a family is absent. Check
      # the returned family before treating the face as an icon font.
      for family in ["Symbols Nerd Font Mono", "Cascadia Mono NF", "Hack Nerd Font Mono"]:
        if r.fontPathIcons.len > 0:
          break
        try:
          let match = execProcess("fc-match", args = ["-f", "%{family}\n%{file}\n", family],
                                  options = {poUsePath}).splitLines()
          if match.len >= 2 and family in match[0].split(',') and fileExists(match[1]):
            r.fontPathIcons = match[1]
        except OSError:
          break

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
    when defined(qeSdl):
      setScissorSdl(x, y, w, h)
    else:
      rlEnableScissorTest()
      # OpenGL FBO scissor origin is bottom-left.
      rlScissor(x, r.renderH - (y + h), w, h)
  else:
    rlDisableScissorTest()

proc setInkBlend(writingInk: bool) =
  # RGB remains normally composited. Alpha in the editor FBO instead tracks
  # text coverage, so the cursor can recolor glyphs without guessing the theme.
  when defined(qeSdl):
    setInkBlendSdl(writingInk)
  else:
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
      (if writingInk: RL_ONE else: RL_ZERO),
      (if writingInk: RL_ONE_MINUS_SRC_ALPHA else: RL_ZERO), RL_FUNC_ADD, RL_FUNC_ADD)
    rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE)

proc ensureTextureMode*(r: var GuiRenderer, writingInk = false) =
  if not r.rtValid:
    return
  if not r.inTextureMode:
    beginTextureMode(r.rt)
    r.inTextureMode = true
    r.applyScissorInTexture()
    setInkBlend(writingInk)
  elif writingInk != r.writingInk:
    setInkBlend(writingInk)
  r.writingInk = writingInk

proc endTextureModeIfActive*(r: var GuiRenderer) =
  if r.inTextureMode:
    rlDrawRenderBatchActive()
    rlDisableScissorTest()
    when not defined(qeSdl):
      rlSetBlendMode(RL_BLEND_ALPHA)
    endTextureMode()
    r.inTextureMode = false

proc recreateRenderTexture*(r: var GuiRenderer, w, h: cint) =
  r.endTextureModeIfActive()
  r.trail.cancel()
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
    clearBackground(EditorClear)
    endTextureMode()
    r.needsRedraw = true

proc updateFontScale*(r: var GuiRenderer): bool =
  r.dpiScale = max(1.0f, getWindowScaleDPI().x)
  let scale = float32(r.fontSize) / 12.0f * r.dpiScale
  result = scale != r.fontScale
  r.fontScale = scale

proc syncFontSettings*(r: var GuiRenderer, qs: ptr QEmacsState) =
  let size = int(qe_embed_font_size())
  let revision = qe_embed_font_revision()
  let facesChanged = revision != r.fontRevision
  if size == r.fontSize and not facesChanged:
    return
  if facesChanged:
    r.fontRevision = revision
    r.findEditorFonts()
    when defined(qeSdl):
      r.preeditFont.closeRasterFont()
      r.preeditSize = 0
  r.fontSize = size
  let scaleChanged = r.updateFontScale()
  if scaleChanged or facesChanged:
    r.trail.cancel()
    r.endTextureModeIfActive()
    qe_embed_invalidate_fonts(qs)
    qe_embed_refresh(qs)

# ---- QEDisplay C Callbacks ----

proc cbInit(userData: pointer, outW, outH: ptr cint): cint {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r.fontSize = int(qe_embed_font_size())
  r.fontRevision = qe_embed_font_revision()
  discard r[].updateFontScale()
  r[].findEditorFonts()

  let rw = getRenderWidth()
  let rh = getRenderHeight()
  r[].recreateRenderTexture(rw, rh)
  when not defined(qeSdl):
    if r.rtValid:
      let shader = loadShaderFromMemory(nil, CursorFragmentShader)
      if shader.id != rlGetShaderIdDefault():
        r.cursorShader = shader
  outW[] = rw
  outH[] = rh
  r.lastInputTime = getTime()
  return if r.rtValid: 0.cint else: -1.cint

proc dropPictures(r: var GuiRenderer) =
  for texture in r.pictures.values:
    if texture.id != 0:
      unloadTexture(texture)
  r.pictures.clear()

when defined(qeSdl):
  proc resetSdlCaches*(r: var GuiRenderer) =
    r.endTextureModeIfActive()
    r.dropPictures()
    r.preeditFont.closeRasterFont()
    r.preeditSize = 0

proc cbClose(userData: pointer) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  r[].endTextureModeIfActive()
  r[].dropPictures()
  when defined(qeSdl):
    r.preeditFont.closeRasterFont()
  else:
    if r.cursorShader.id != 0:
      unloadShader(r.cursorShader)
      r.cursorShader = RlShader()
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
  clearBackground(EditorClear)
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

proc glyphAdvance(slot: var FontSlot, cp: uint32): cfloat =
  if not slot.isFallback:
    return slot.raster.advance(cp)
  let advance = getGlyphInfo(slot.rlFont, cint(cp)).advanceX
  let w = if advance != 0: cfloat(advance) else: getGlyphAtlasRec(slot.rlFont, cint(cp)).width
  return w * cfloat(slot.pixelSize) / cfloat(slot.rlFont.baseSize)

proc cbOpenFont(userData: pointer, style, size: cint, outAscent, outDescent: ptr cint): pointer {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  if (style and QE_EMBED_FONT_FALLBACK_MASK) != 0:
    return nil

  let baseSize = if size > 0: size else: 12.cint
  let pxSize = max(8.cint, cint(round(float32(baseSize) * r.fontScale)))

  let useItalic = (style and QE_EMBED_FONT_ITALIC) != 0
  let fontPath = if useItalic: r.fontPathItalic else: r.fontPathRegular

  let slot = cast[ptr FontSlot](alloc0(sizeof(FontSlot)))
  slot.pixelSize = pxSize
  slot.isFallback = not slot.raster.openRasterFont(fontPath, r.fontPathRegular,
                                                   r.fontPathIcons, r.cjkFont, pxSize)
  if slot.isFallback:
    if r.warnIconWithoutPrimary:
      stderr.writeLine("qegui: cannot use the configured icon font with the built-in bitmap font")
      r.warnIconWithoutPrimary = false
    slot.rlFont = getFontDefault()
    if not isFontValid(slot.rlFont) or slot.rlFont.baseSize <= 0:
      dealloc(slot)
      return nil
    let lineH = cint(round(float32(pxSize) * 1.20f))
    slot.topPad = (lineH - pxSize) div 2
    slot.ascent = cint(round(float32(pxSize) * 0.80f)) + slot.topPad
    slot.descent = max(1.cint, lineH - slot.ascent)
  else:
    slot.ascent = slot.raster.ascent
    slot.descent = slot.raster.descent

  outAscent[] = slot.ascent
  outDescent[] = slot.descent
  return slot

proc cbCloseFont(userData: pointer, fontHandle: pointer) {.cdecl.} =
  if fontHandle != nil:
    let slot = cast[ptr FontSlot](fontHandle)
    slot.raster.closeRasterFont()
    dealloc(slot)

proc cbTextMetrics(userData: pointer, fontHandle: pointer,
                   style, ascent, descent: cint,
                   codepoints: ptr uint32, len: cint,
                   outAscent, outDescent, outWidth: ptr cint) {.cdecl.} =
  let slot = cast[ptr FontSlot](fontHandle)
  if slot == nil or len <= 0 or codepoints == nil:
    outAscent[] = ascent
    outDescent[] = descent
    outWidth[] = 0
    return

  outAscent[] = slot.ascent
  outDescent[] = slot.descent
  let cps = cast[ptr UncheckedArray[uint32]](codepoints)
  var width = 0.0f
  for i in 0 ..< int(len):
    width += slot[].glyphAdvance(cps[i])
  outWidth[] = cint(round(width))

proc cbDrawText(userData: pointer, fontHandle: pointer,
                style, ascent, descent: cint,
                x, yBaseline: cint,
                codepoints: ptr uint32, len: cint, argb: uint32) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  let slot = cast[ptr FontSlot](fontHandle)
  if slot == nil or len <= 0 or codepoints == nil:
    return

  r[].ensureTextureMode(writingInk = true)
  let col = argbToRlColor(argb)
  let cps = cast[ptr UncheckedArray[uint32]](codepoints)
  var pen = cfloat(x)
  for i in 0 ..< int(len):
    let cp = cps[i]
    if slot.isFallback:
      drawTextCodepoint(slot.rlFont, cint(cp),
                        RlVector2(x: pen, y: cfloat(yBaseline - slot.ascent + slot.topPad)),
                        cfloat(slot.pixelSize), col)
    else:
      slot.raster.drawGlyph(cp, pen, cfloat(yBaseline), col)
    pen += slot[].glyphAdvance(cp)

  # Draw bold synthesis if needed? CascadiaMono bold isn't separate; keep crisp or underline/box:
  let decoMask = QE_EMBED_FONT_UNDERLINE or QE_EMBED_FONT_OVERLINE or
                 QE_EMBED_FONT_LINE_THROUGH or QE_EMBED_FONT_BOX
  if (style and decoMask) != 0:
    let w = cint(round(pen - cfloat(x)))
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
  let ch = max(1.cint, h)
  r.trail.track((cx, y, cw, ch), qe_embed_cursor_trail_ms(),
                qe_embed_cursor_trail_threshold())
  r.cursorX = cx
  r.cursorY = y
  r.cursorW = cw
  r.cursorH = ch
  when defined(qeSdl):
    setImeArea(cx, y, cw, ch)
  r.cursorVisible = true
  r.needsRedraw = true

proc cbDrawPicture(userData, id, pixels: pointer, width, height,
                   x, y, w, h, sx, sy, sw, sh: cint): cint {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  if not r.rtValid or w <= 0 or h <= 0 or sw <= 0 or sh <= 0:
    return -1

  if not r.pictures.hasKey(id):
    # Borrow the decoded pixels only for the synchronous upload. Image mode
    # owns the buffer, and the GPU copy stays valid across resize/redraw.
    let image = RlImage(data: pixels, width: width, height: height, mipmaps: 1,
                        format: PIXELFORMAT_UNCOMPRESSED_R8G8B8A8)
    let texture = loadTextureFromImage(image)
    if texture.id != 0:
      setTextureFilter(texture, TEXTURE_FILTER_BILINEAR)
    r.pictures[id] = texture

  let texture = r.pictures[id]
  if texture.id == 0:
    return -1
  r[].ensureTextureMode()
  let src = RlRectangle(x: cfloat(sx), y: cfloat(sy), width: cfloat(sw), height: cfloat(sh))
  let dst = RlRectangle(x: cfloat(x), y: cfloat(y), width: cfloat(w), height: cfloat(h))
  drawTexturePro(texture, src, dst, RlVector2(), 0.0f,
                 RlColor(r: 255, g: 255, b: 255, a: 255))
  r.needsRedraw = true
  return 0

proc cbReleasePicture(userData, id: pointer) {.cdecl.} =
  let r = cast[ptr GuiRenderer](userData)
  let texture = r.pictures.getOrDefault(id)
  if texture.id != 0:
    if r.inTextureMode:
      rlDrawRenderBatchActive()
    unloadTexture(texture)
  r.pictures.del(id)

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
    on_set_clipboard: cbSetClipboard,
    on_get_clipboard: cbGetClipboard,
    on_draw_picture: cbDrawPicture,
    on_release_picture: cbReleasePicture,
  )

proc cross2d(a, b, c: RlVector2): float32 {.inline.} =
  (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)

proc drawFilledTri(v1, v2, v3: RlVector2, col: RlColor) {.inline.} =
  # Raylib's DrawTriangle requires counter-clockwise winding in screen coordinates (cross2d < 0).
  if cross2d(v1, v2, v3) > 0.0f:
    drawTriangle(v1, v3, v2, col)
  else:
    drawTriangle(v1, v2, v3, col)

proc drawTrail(r: GuiRenderer, q: TrailQuad, scale: float32, alpha: uint8) =
  var p: array[4, RlVector2]
  for i in 0 .. 3:
    p[i] = RlVector2(x: q[i].x / scale, y: q[i].y / scale)
  let col = RlColor(r: 255, g: 255, b: 255, a: alpha)
  let s0 = cross2d(p[0], p[1], p[2])
  let s2 = cross2d(p[2], p[3], p[0])
  if (s0 >= 0.0f and s2 >= 0.0f) or (s0 <= 0.0f and s2 <= 0.0f):
    drawFilledTri(p[0], p[1], p[2], col)
    drawFilledTri(p[0], p[2], p[3], col)
  else:
    drawFilledTri(p[1], p[2], p[3], col)
    drawFilledTri(p[1], p[3], p[0], col)

proc drawCursorFill(r: GuiRenderer, x, y, w, h: cint, opacity: uint8) =
  let tint = RlColor(r: 255, g: 255, b: 255, a: opacity)
  let dst = RlRectangle(x: cfloat(x), y: cfloat(y), width: cfloat(w), height: cfloat(h))
  when defined(qeSdl):
    if opacity == 255 and r.rtValid and canDrawCursorInkSdl():
      let src = RlRectangle(x: cfloat(r.cursorX), y: cfloat(r.cursorY),
                            width: cfloat(r.cursorW), height: cfloat(r.cursorH))
      drawRectangle(x, y, w, h, tint)
      drawCursorInkSdl(r.rt.texture, src, dst)
    else:
      let fill = if opacity == 255: 155'u8 else: opacity
      drawRectangle(x, y, w, h, RlColor(r: 255, g: 255, b: 255, a: fill))
      if opacity == 255:
        drawRectangleLines(x, y, w, h, tint)
  else:
    if opacity < 255 or not r.rtValid or r.cursorShader.id == 0:
      # An intermediate blend between light original ink and dark recolored
      # ink can erase contrast; leave the original ink under translucent fills.
      drawRectangle(x, y, w, h, tint)
      return
    let src = RlRectangle(x: cfloat(r.cursorX), y: cfloat(r.renderH - r.cursorY - r.cursorH),
                          width: cfloat(r.cursorW), height: -cfloat(r.cursorH))
    beginShaderMode(r.cursorShader)
    drawTexturePro(r.rt.texture, src, dst, RlVector2(), 0.0f, tint)
    endShaderMode()

when defined(qeSdl):
  proc drawPreedit(r: var GuiRenderer) =
    if r.preedit.len == 0 or not r.cursorVisible or not isWindowFocused():
      return
    let size = max(8.cint, cint(round(cfloat(r.fontSize) * r.dpiScale)))
    if r.preeditSize != size:
      r.preeditFont.closeRasterFont()
      r.preeditSize = size
      discard r.preeditFont.openRasterFont(r.fontPathRegular, r.fontPathRegular,
                                            r.fontPathIcons, r.cjkFont, size)
    if r.preeditFont.ascent == 0:
      return
    var width, cursorOffset: cfloat
    var count = 0
    let text = r.preedit.toRunes()
    for rune in text:
      let advance = r.preeditFont.advance(uint32(rune))
      width += advance
      if count < r.preeditCursor: cursorOffset += advance
      inc count
    let height = r.preeditFont.ascent + r.preeditFont.descent
    let x = max(0.cint, min(r.cursorX, r.renderW - cint(ceil(width)) - 4))
    let y = max(0.cint, min(r.cursorY, r.renderH - height))
    let ink = RlColor(r: 255, g: 255, b: 255, a: 255)
    drawRectangle(x, y, cint(ceil(width)) + 4, height, DraculaBg)
    drawRectangle(x, y + height - 1, cint(ceil(width)) + 4, 1, ink)
    var pen = cfloat(x + 2)
    for rune in text:
      r.preeditFont.drawGlyph(uint32(rune), pen, cfloat(y + r.preeditFont.ascent), ink)
      pen += r.preeditFont.advance(uint32(rune))
    if r.preeditCursor >= 0:
      drawRectangle(x + 2 + cint(round(cursorOffset)), y + 2, 1, max(1.cint, height - 4), ink)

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
      height: (when defined(qeSdl): cfloat(r.rt.texture.height) else: -cfloat(r.rt.texture.height))
    )
    let dst = RlRectangle(
      x: 0.0f, y: 0.0f,
      width: cfloat(sw),
      height: cfloat(sh)
    )
    # The editor frame is already composited over its own background.
    # Copy it as-is rather than blending semi-transparent pixels a second time.
    when defined(qeSdl):
      copyFrameSdl(r.rt.texture, src, dst)
    else:
      rlDrawRenderBatchActive()
      rlDisableColorBlend()
      drawTexturePro(r.rt.texture, src, dst, RlVector2(x: 0.0f, y: 0.0f), 0.0f,
                     RlColor(r: 255'u8, g: 255'u8, b: 255'u8, a: 255'u8))
      rlDrawRenderBatchActive()
      rlEnableColorBlend()

  if r.cursorVisible:
    let scale = when defined(qeSdl): 1.0f
                else: (if r.dpiScale > 0.0f: r.dpiScale else: 1.0f)
    let cx = cint(round(cfloat(r.cursorX) / scale))
    let cy = cint(round(cfloat(r.cursorY) / scale))
    let cw = max(2.cint, cint(round(cfloat(r.cursorW) / scale)))
    let ch = max(2.cint, cint(round(cfloat(r.cursorH) / scale)))

    let focused = isWindowFocused()
    let trailMs = qe_embed_cursor_trail_ms()
    if not focused or trailMs <= 0:
      r.trail.snap()
    let trailActive = focused and r.trail.advance(now, trailMs)
    let idle = now - r.lastInputTime
    let blinkOn = (idle < 0.6) or (int((idle - 0.6) * 2.0) mod 2 == 0)
    if focused:
      let opacity = uint8(qe_embed_cursor_opacity())
      if trailActive:
        let trailAlpha = if opacity > 0: max(180'u8, opacity) else: 200'u8
        r.drawTrail(r.trail.quad(), scale, trailAlpha)
      if blinkOn or trailActive:
        if opacity > 0:
          r.drawCursorFill(cx, cy, cw, ch, opacity)
        if opacity < 255:
          drawRectangleLines(cx, cy, cw, ch, RlColor(r: 255, g: 255, b: 255, a: 255))
    else:
      drawRectangleLines(cx, cy, cw, ch, RlColor(r: 255, g: 255, b: 255, a: 155))

  when defined(qeSdl):
    r.drawPreedit()
  endDrawing()
  r.needsRedraw = false
