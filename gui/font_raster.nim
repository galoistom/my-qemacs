## FreeType glyph rasterization for the Raylib frontend. No font dependency
## is added to the terminal editor or the embedded QEmacs library.
import std/[math, tables]
import raylib_ffi

{.pragma: ft, header: "freetype/freetype.h".}

type
  FtLibrary {.importc: "FT_Library", ft.} = pointer
  FtFace {.importc: "FT_Face", ft.} = ptr FtFaceRec
  FtFaceRec {.importc: "FT_FaceRec", ft, bycopy.} = object
    unitsPerEm {.importc: "units_per_EM".}: cushort
    ascender, descender: cshort
    glyph: ptr FtGlyphSlot
    size: ptr FtSize
  FtSize {.importc: "FT_SizeRec", ft, bycopy.} = object
    metrics: FtSizeMetrics
  FtSizeMetrics {.importc: "FT_Size_Metrics", ft, bycopy.} = object
    ascender, descender: clong
  FtGlyphSlot {.importc: "FT_GlyphSlotRec", ft, bycopy.} = object
    advance: FtVector
    bitmap: FtBitmap
    bitmapLeft {.importc: "bitmap_left".}: cint
    bitmapTop {.importc: "bitmap_top".}: cint
  FtVector {.importc: "FT_Vector", ft, bycopy.} = object
    x: clong
  FtBitmap {.importc: "FT_Bitmap", ft, bycopy.} = object
    rows, width: cuint
    pitch: cint
    buffer: ptr UncheckedArray[uint8]
    pixelMode {.importc: "pixel_mode".}: uint8

proc ftInit(lib: ptr FtLibrary): cint {.importc: "FT_Init_FreeType", ft.}
proc ftDone(lib: FtLibrary): cint {.importc: "FT_Done_FreeType", ft.}
proc ftNewFace(lib: FtLibrary, path: cstring, index: clong, face: ptr FtFace): cint {.importc: "FT_New_Face", ft.}
proc ftDoneFace(face: FtFace): cint {.importc: "FT_Done_Face", ft.}
proc ftSetCharSize(face: FtFace, w, h: clong, xdpi, ydpi: cuint): cint {.importc: "FT_Set_Char_Size", ft.}
proc ftGlyphIndex(face: FtFace, cp: culong): cuint {.importc: "FT_Get_Char_Index", ft.}
proc ftLoadGlyph(face: FtFace, idx: cuint, flags: cint): cint {.importc: "FT_Load_Glyph", ft.}
proc ftRenderGlyph(glyph: ptr FtGlyphSlot, mode: cint): cint {.importc: "FT_Render_Glyph", ft.}
proc qe_wcwidth(cp: cuint): cint {.importc, header: "wcwidth.h".}

const
  AtlasSize = 512.cint
  MaxAtlasPages = 8
  MaxCachedGlyphs = 4096
  FtNoBitmap = 1.cint shl 3
  FtPixelModeMono = 1'u8
  FtPixelModeGray = 2'u8
  White = RlColor(r: 255, g: 255, b: 255, a: 255)

type
  Glyph = object
    face: FtFace
    index: cuint
    advance: cfloat
    icon: bool
    prepared: bool
    texture: RlTexture2D
    rect: RlRectangle
    left, top: cint

  FontFaceSpec* = object
    path*: string
    index*: clong

  RasterFont* = object
    lib: FtLibrary
    primary, cjk, icons: FtFace
    glyphs: Table[uint32, Glyph]
    pages: seq[RlTexture2D]
    atlasX, atlasY, rowH: cint
    cellWidth: cfloat
    ascent*, descent*: cint

proc openFace(font: RasterFont, path: string, pixelSize: cint, index = 0.clong): FtFace =
  if path.len == 0 or ftNewFace(font.lib, path.cstring, index, addr result) != 0:
    return nil
  # Preserve the former stb_truetype sizing: pixelSize is the approximate
  # ascender–descender span, not the em size.
  let span = cint(result.ascender) - cint(result.descender)
  if span <= 0 or result.unitsPerEm == 0 or
      ftSetCharSize(result, 0, clong(pixelSize) * 64 * clong(result.unitsPerEm) div clong(span), 72, 72) != 0:
    discard ftDoneFace(result)
    return nil

proc isScalableFontFile*(path: string): bool =
  var font: RasterFont
  if ftInit(addr font.lib) != 0:
    return false
  let face = font.openFace(path, 15)
  if face != nil:
    discard ftDoneFace(face)
  discard ftDone(font.lib)
  return face != nil

proc openRasterFont*(font: var RasterFont, path, regular, icons: string,
                     cjk: FontFaceSpec, pixelSize: cint): bool =
  if ftInit(addr font.lib) != 0:
    return false
  font.primary = font.openFace(path, pixelSize)
  if font.primary == nil and path != regular:
    font.primary = font.openFace(regular, pixelSize)
  if font.primary == nil:
    discard ftDone(font.lib)
    font.lib = nil
    return false
  font.icons = font.openFace(icons, pixelSize)
  font.cjk = font.openFace(cjk.path, pixelSize, cjk.index)
  let metrics = font.primary.size.metrics
  let pad = cint(round(float32(pixelSize) * 0.10f))
  font.ascent = max(1.cint, cint(metrics.ascender div 64) + pad)
  font.descent = max(1.cint, cint(-metrics.descender div 64) + pad)
  if ftLoadGlyph(font.primary, ftGlyphIndex(font.primary, 32), FtNoBitmap) == 0:
    font.cellWidth = cfloat(font.primary.glyph.advance.x) / 64
  if font.cellWidth <= 0:
    font.cellWidth = cfloat(pixelSize) * 0.5f
  return true

proc releaseAtlas(font: var RasterFont) =
  if font.pages.len > 0:
    rlDrawRenderBatchActive()
    for texture in font.pages:
      unloadTexture(texture)
    font.pages.setLen(0)
  font.atlasX = 0
  font.atlasY = 0
  font.rowH = 0

proc closeRasterFont*(font: var RasterFont) =
  font.releaseAtlas()
  if font.lib != nil:
    if font.icons != nil:
      discard ftDoneFace(font.icons)
    if font.cjk != nil:
      discard ftDoneFace(font.cjk)
    discard ftDoneFace(font.primary)
    discard ftDone(font.lib)
  reset(font)

proc isPrivate(cp: uint32): bool =
  cp in 0xE000'u32 .. 0xF8FF'u32 or cp in 0xF0000'u32 .. 0xFFFFD'u32 or
    cp in 0x100000'u32 .. 0x10FFFD'u32

proc lookup(font: RasterFont, cp: uint32): Glyph =
  if cp.isPrivate and font.icons != nil:
    result.index = ftGlyphIndex(font.icons, culong(cp))
    if result.index != 0:
      result.face = font.icons
  if result.face == nil:
    result.index = ftGlyphIndex(font.primary, culong(cp))
    if result.index != 0:
      result.face = font.primary
  if result.face == nil and font.cjk != nil:
    result.index = ftGlyphIndex(font.cjk, culong(cp))
    if result.index != 0:
      result.face = font.cjk
  if result.face == nil and font.icons != nil:
    result.index = ftGlyphIndex(font.icons, culong(cp))
    if result.index != 0:
      result.face = font.icons
  if result.face == nil:
    result.face = font.primary
    result.index = ftGlyphIndex(font.primary, 0xFFFD)
    if result.index == 0:
      result.index = ftGlyphIndex(font.primary, culong(ord('?')))
  if ftLoadGlyph(result.face, result.index, FtNoBitmap) == 0:
    result.advance = cfloat(result.face.glyph.advance.x) / 64
  result.icon = cp.isPrivate
  if result.icon:
    result.advance = font.cellWidth
  elif result.face == font.cjk and qe_wcwidth(cuint(cp)) == 2:
    # Keep fullwidth fallback glyphs on the primary font's terminal grid.
    result.advance = 2.0f * font.cellWidth

proc glyphFor(font: var RasterFont, cp: uint32): var Glyph =
  if not font.glyphs.hasKey(cp):
    if font.glyphs.len >= MaxCachedGlyphs:
      font.releaseAtlas()
      font.glyphs.clear()
    font.glyphs[cp] = font.lookup(cp)
  result = font.glyphs[cp]

proc advance*(font: var RasterFont, cp: uint32): cfloat =
  font.glyphFor(cp).advance

proc prepareGlyph(font: var RasterFont, glyph: var Glyph) =
  glyph.prepared = true
  if ftLoadGlyph(glyph.face, glyph.index, FtNoBitmap) != 0 or
      ftRenderGlyph(glyph.face.glyph, 0) != 0:
    return
  let bitmap = glyph.face.glyph.bitmap
  let w = cint(bitmap.width)
  let h = cint(bitmap.rows)
  if w <= 0 or h <= 0 or w + 2 > AtlasSize or h + 2 > AtlasSize or
      bitmap.pixelMode notin [FtPixelModeMono, FtPixelModeGray]:
    return
  if font.atlasX + w + 1 > AtlasSize:
    font.atlasX = 1
    font.atlasY += font.rowH + 1
    font.rowH = 0
  if font.pages.len == 0 or font.atlasY + h + 1 > AtlasSize:
    if font.pages.len == MaxAtlasPages:
      font.releaseAtlas()
      # Keep glyph metrics, but repack images on their next use.
      for item in font.glyphs.mvalues:
        item.prepared = false
        item.texture.id = 0
      glyph.prepared = true
    let image = genImageColor(AtlasSize, AtlasSize, RlColor())
    let texture = loadTextureFromImage(image)
    unloadImage(image)
    if texture.id == 0:
      return
    setTextureFilter(texture, TEXTURE_FILTER_POINT)
    font.pages.add(texture)
    font.atlasX = 1
    font.atlasY = 1
    font.rowH = 0
  var pixels = newSeq[RlColor](int(w) * int(h))
  for y in 0 ..< int(h):
    let pitch = int(bitmap.pitch)
    let row = if pitch >= 0: y * pitch else: (int(h) - 1 - y) * -pitch
    for x in 0 ..< int(w):
      let alpha = if bitmap.pixelMode == FtPixelModeMono:
                    (if (bitmap.buffer[row + x div 8] and (0x80'u8 shr (x mod 8))) != 0: 255'u8 else: 0'u8)
                  else: bitmap.buffer[row + x]
      pixels[y * int(w) + x] = RlColor(r: White.r, g: White.g, b: White.b, a: alpha)
  glyph.texture = font.pages[^1]
  glyph.rect = RlRectangle(x: cfloat(font.atlasX), y: cfloat(font.atlasY), width: cfloat(w), height: cfloat(h))
  glyph.left = glyph.face.glyph.bitmapLeft
  glyph.top = glyph.face.glyph.bitmapTop
  updateTextureRec(glyph.texture, glyph.rect, addr pixels[0])
  font.atlasX += w + 1
  font.rowH = max(font.rowH, h)

proc drawGlyph*(font: var RasterFont, cp: uint32, x, baseline: cfloat, color: RlColor) =
  var glyph = addr font.glyphFor(cp)
  if not glyph.prepared:
    font.prepareGlyph(glyph[])
  if glyph.texture.id == 0:
    return
  var dst = RlRectangle(x: x + cfloat(glyph.left), y: baseline - cfloat(glyph.top),
                        width: glyph.rect.width, height: glyph.rect.height)
  if glyph.icon or (glyph.face == font.cjk and glyph.advance > 0):
    let width = if glyph.icon: font.cellWidth else: glyph.advance
    let lineH = cfloat(font.ascent + font.descent)
    let scale = min(1.0f, min(width / dst.width, lineH / dst.height))
    dst.width *= scale
    dst.height *= scale
    dst.x = x + (width - dst.width) * 0.5f
    dst.y = clamp(baseline - cfloat(glyph.top) * scale,
                  baseline - cfloat(font.ascent), baseline + cfloat(font.descent) - dst.height)
  drawTexturePro(glyph.texture, glyph.rect, dst, RlVector2(), 0.0f, color)
