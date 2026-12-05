## SDL3 drawing backend for the shared QEmacs renderer and FreeType atlas.
## The Rl* value types mirror the drawing interface used by the Raylib backend;
## no Raylib headers or libraries are used by this module.
import std/[math, os]
import key_codes
export key_codes

{.pragma: sdl, header: "<SDL3/SDL.h>".}

type
  SdlWindow {.importc: "SDL_Window", sdl, incompleteStruct.} = object
  SdlRenderer {.importc: "SDL_Renderer", sdl, incompleteStruct.} = object
  SdlTexture {.importc: "SDL_Texture", sdl, incompleteStruct.} = object
  SdlRect {.importc: "SDL_Rect", sdl, bycopy.} = object
    x, y, w, h: cint
  SdlPoint {.importc: "SDL_FPoint", sdl, bycopy.} = object
    x, y: cfloat
  SdlFColor {.importc: "SDL_FColor", sdl, bycopy.} = object
    r, g, b, a: cfloat
  SdlVertex {.importc: "SDL_Vertex", sdl, bycopy.} = object
    position: SdlPoint
    color: SdlFColor
    tex_coord: SdlPoint
  SdlFRect {.importc: "SDL_FRect", sdl, bycopy.} = object
    x, y, w, h: cfloat
  SdlKey* {.importc: "SDL_KeyboardEvent", sdl, bycopy.} = object
    scancode*: cint
    mods* {.importc: "mod".}: uint16
    repeat*: bool
  SdlText {.importc: "SDL_TextInputEvent", sdl, bycopy.} = object
    text*: cstring
  SdlEdit {.importc: "SDL_TextEditingEvent", sdl, bycopy.} = object
    text*: cstring
    start*, length*: cint
  SdlMotion {.importc: "SDL_MouseMotionEvent", sdl, bycopy.} = object
    x*, y*: cfloat
    state*: cuint
  SdlButton {.importc: "SDL_MouseButtonEvent", sdl, bycopy.} = object
    x*, y*: cfloat
    button*: uint8
  SdlWheel {.importc: "SDL_MouseWheelEvent", sdl, bycopy.} = object
    y*, mouse_x*, mouse_y*: cfloat
    direction*: cuint
  SdlEvent* {.importc: "SDL_Event", sdl, union, bycopy.} = object
    kind* {.importc: "type".}: cuint
    key*: SdlKey
    text*: SdlText
    edit*: SdlEdit
    motion*: SdlMotion
    button*: SdlButton
    wheel*: SdlWheel

  RlVector2* = object
    x*, y*: cfloat
  RlColor* = object
    r*, g*, b*, a*: uint8
  RlRectangle* = object
    x*, y*, width*, height*: cfloat
  RlTexture2D* = object
    id*: uint
    width*, height*: cint
  RlRenderTexture2D* = object
    texture*: RlTexture2D
  RlImage* = object
    data*: pointer
    width*, height*, mipmaps*, format*: cint
  RlFont* = object
    baseSize*: cint
  RlGlyphInfo* = object
    advanceX*: cint

var
  SDL_EVENT_QUIT* {.importc, sdl.}: cuint
  SDL_EVENT_WINDOW_CLOSE_REQUESTED* {.importc, sdl.}: cuint
  SDL_EVENT_WINDOW_FOCUS_LOST* {.importc, sdl.}: cuint
  SDL_EVENT_KEY_DOWN* {.importc, sdl.}: cuint
  SDL_EVENT_KEY_UP* {.importc, sdl.}: cuint
  SDL_EVENT_RENDER_TARGETS_RESET* {.importc, sdl.}: cuint
  SDL_EVENT_RENDER_DEVICE_RESET* {.importc, sdl.}: cuint
  SDL_EVENT_TEXT_INPUT* {.importc, sdl.}: cuint
  SDL_EVENT_TEXT_EDITING* {.importc, sdl.}: cuint
  SDL_EVENT_MOUSE_MOTION* {.importc, sdl.}: cuint
  SDL_EVENT_MOUSE_BUTTON_DOWN* {.importc, sdl.}: cuint
  SDL_EVENT_MOUSE_BUTTON_UP* {.importc, sdl.}: cuint
  SDL_EVENT_MOUSE_WHEEL* {.importc, sdl.}: cuint
  SDL_MOUSEWHEEL_FLIPPED* {.importc, sdl.}: cuint
  SDL_BUTTON_LMASK* {.importc, sdl.}: cuint
  SDL_BUTTON_LEFT* {.importc, sdl.}: uint8
  SDL_BUTTON_MIDDLE* {.importc, sdl.}: uint8
  SDL_BUTTON_RIGHT* {.importc, sdl.}: uint8
  SDL_KMOD_SHIFT* {.importc, sdl.}: uint16
  SDL_KMOD_CTRL* {.importc, sdl.}: uint16
  SDL_KMOD_LALT* {.importc, sdl.}: uint16
  SDL_KMOD_RALT* {.importc, sdl.}: uint16
  SDL_KMOD_LGUI* {.importc, sdl.}: uint16
  SDL_KMOD_RGUI* {.importc, sdl.}: uint16
  SDL_KMOD_MODE* {.importc, sdl.}: uint16
  SDL_INIT_VIDEO {.importc, sdl.}: cuint
  SDL_PIXELFORMAT_RGBA32 {.importc, sdl.}: cuint
  SDL_WINDOW_RESIZABLE {.importc, sdl.}: uint64
  SDL_WINDOW_HIGH_PIXEL_DENSITY {.importc, sdl.}: uint64
  SDL_WINDOW_INPUT_FOCUS {.importc, sdl.}: uint64
  SDL_TEXTUREACCESS_STATIC {.importc, sdl.}: cint
  SDL_TEXTUREACCESS_TARGET {.importc, sdl.}: cint
  SDL_SCALEMODE_NEAREST {.importc, sdl.}: cint
  SDL_SCALEMODE_LINEAR {.importc, sdl.}: cint
  SDL_BLENDFACTOR_SRC_ALPHA {.importc, sdl.}: cint
  SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA {.importc, sdl.}: cint
  SDL_BLENDFACTOR_ZERO {.importc, sdl.}: cint
  SDL_BLENDOPERATION_ADD {.importc, sdl.}: cint
  SDL_BLENDMODE_BLEND {.importc, sdl.}: cuint
  SDL_BLENDMODE_NONE {.importc, sdl.}: cuint

const
  TEXTURE_FILTER_POINT* = 0.cint
  TEXTURE_FILTER_BILINEAR* = 1.cint
  PIXELFORMAT_UNCOMPRESSED_R8G8B8A8* = 7.cint

proc SDL_SetHint(name, value: cstring): bool {.importc, sdl.}
proc SDL_Init(flags: cuint): bool {.importc, sdl.}
proc SDL_Quit() {.importc, sdl.}
proc SDL_GetError(): cstring {.importc, sdl.}
proc SDL_GetCurrentVideoDriver(): cstring {.importc, sdl.}
proc SDL_CreateWindowAndRenderer(title: cstring, w, h: cint, flags: uint64,
                                 window: ptr ptr SdlWindow, renderer: ptr ptr SdlRenderer): bool {.importc, sdl.}
proc SDL_DestroyWindow(window: ptr SdlWindow) {.importc, sdl.}
proc SDL_DestroyRenderer(renderer: ptr SdlRenderer) {.importc, sdl.}
proc SDL_GetWindowFlags(window: ptr SdlWindow): uint64 {.importc, sdl.}
proc SDL_GetWindowDisplayScale(window: ptr SdlWindow): cfloat {.importc, sdl.}
proc SDL_GetWindowPixelDensity(window: ptr SdlWindow): cfloat {.importc, sdl.}
proc SDL_GetWindowSizeInPixels(window: ptr SdlWindow, w, h: ptr cint): bool {.importc, sdl.}
proc SDL_StartTextInput(window: ptr SdlWindow): bool {.importc, sdl.}
proc SDL_ClearComposition(window: ptr SdlWindow): bool {.importc, sdl.}
proc SDL_SetTextInputArea(window: ptr SdlWindow, rect: ptr SdlRect, cursor: cint): bool {.importc, sdl.}
proc SDL_PollEvent*(event: ptr SdlEvent): bool {.importc, sdl.}
proc SDL_GetTicksNS(): uint64 {.importc, sdl.}
proc SDL_Delay(ms: cuint) {.importc, sdl.}
proc SDL_SetRenderVSync(renderer: ptr SdlRenderer, interval: cint): bool {.importc, sdl.}
proc SDL_RenderPresent(renderer: ptr SdlRenderer): bool {.importc, sdl.}
proc SDL_SetRenderTarget(renderer: ptr SdlRenderer, target: ptr SdlTexture): bool {.importc, sdl.}
proc SDL_CreateTexture(renderer: ptr SdlRenderer, format: cuint, access, w, h: cint): ptr SdlTexture {.importc, sdl.}
proc SDL_DestroyTexture(texture: ptr SdlTexture) {.importc, sdl.}
proc SDL_UpdateTexture(texture: ptr SdlTexture, rect: ptr SdlRect, pixels: pointer, pitch: cint): bool {.importc, sdl.}
proc SDL_SetTextureScaleMode(texture: ptr SdlTexture, mode: cint): bool {.importc, sdl.}
proc SDL_SetTextureBlendMode(texture: ptr SdlTexture, mode: cuint): bool {.importc, sdl.}
proc SDL_SetTextureColorMod(texture: ptr SdlTexture, r, g, b: uint8): bool {.importc, sdl.}
proc SDL_SetTextureAlphaMod(texture: ptr SdlTexture, alpha: uint8): bool {.importc, sdl.}
proc SDL_RenderTexture(renderer: ptr SdlRenderer, texture: ptr SdlTexture,
                       src, dst: ptr SdlFRect): bool {.importc, sdl.}
proc SDL_ComposeCustomBlendMode(srcColor, dstColor, colorOp,
                               srcAlpha, dstAlpha, alphaOp: cint): cuint {.importc, sdl.}
proc SDL_SetRenderDrawColor(renderer: ptr SdlRenderer, r, g, b, a: uint8): bool {.importc, sdl.}
proc SDL_SetRenderDrawBlendMode(renderer: ptr SdlRenderer, blend: cuint): bool {.importc, sdl.}
proc SDL_RenderClear(renderer: ptr SdlRenderer): bool {.importc, sdl.}
proc SDL_RenderFillRect(renderer: ptr SdlRenderer, rect: ptr SdlFRect): bool {.importc, sdl.}
proc SDL_RenderRect(renderer: ptr SdlRenderer, rect: ptr SdlFRect): bool {.importc, sdl.}
proc SDL_RenderGeometry(renderer: ptr SdlRenderer, texture: ptr SdlTexture,
                        vertices: ptr SdlVertex, count: cint, indices: ptr cint, nindices: cint): bool {.importc, sdl.}
proc SDL_SetRenderClipRect(renderer: ptr SdlRenderer, rect: ptr SdlRect): bool {.importc, sdl.}
proc SDL_RenderDebugText(renderer: ptr SdlRenderer, x, y: cfloat, text: cstring): bool {.importc, sdl.}
proc SDL_GetClipboardText(): cstring {.importc, sdl.}
proc SDL_SetClipboardText(text: cstring): bool {.importc, sdl.}
proc SDL_free(payload: pointer) {.importc, sdl.}

var
  window: ptr SdlWindow
  renderer: ptr SdlRenderer
  hasVsync: bool
  frameStart: uint64
  targetActive, writingInk, maskValid: bool
  imageBlend: cuint
  closePending*, renderResetPending*, deviceResetPending*: bool
  clipboardText: string
  lastW, lastH: cint
  lastScale: cfloat
  imeArea: array[4, cint]

proc closeWindow*() =
  if renderer != nil:
    SDL_DestroyRenderer(renderer)
    renderer = nil
  if window != nil:
    SDL_DestroyWindow(window)
    window = nil
  SDL_Quit()

proc initSdlWindow*(w, h: cint, title: cstring): bool =
  # We draw the composition ourselves but leave candidate UI to the IME.
  discard SDL_SetHint("SDL_IME_IMPLEMENTED_UI", "composition")
  if not SDL_Init(SDL_INIT_VIDEO) or not SDL_CreateWindowAndRenderer(title, w, h,
      SDL_WINDOW_RESIZABLE or SDL_WINDOW_HIGH_PIXEL_DENSITY, addr window, addr renderer):
    stderr.writeLine("qegui-sdl: " & $SDL_GetError())
    closeWindow()
    return false
  hasVsync = SDL_SetRenderVSync(renderer, 1)
  imageBlend = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
    SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ZERO, SDL_BLENDOPERATION_ADD)
  if not SDL_StartTextInput(window):
    stderr.writeLine("qegui-sdl: cannot enable text input: " & $SDL_GetError())
  if existsEnv("QEGUI_SDL_DEBUG"):
    stderr.writeLine("qegui-sdl: video driver: " & $SDL_GetCurrentVideoDriver())
  discard SDL_GetWindowSizeInPixels(window, addr lastW, addr lastH)
  lastScale = SDL_GetWindowDisplayScale(window)
  return true

proc getTime*(): float64 = float64(SDL_GetTicksNS()) / 1e9
proc isWindowFocused*(): bool = (SDL_GetWindowFlags(window) and SDL_WINDOW_INPUT_FOCUS) != 0
proc windowShouldClose*(): bool =
  result = closePending
  closePending = false
proc getRenderWidth*(): cint = discard SDL_GetWindowSizeInPixels(window, addr result, nil)
proc getRenderHeight*(): cint = discard SDL_GetWindowSizeInPixels(window, nil, addr result)
proc getScreenWidth*(): cint = getRenderWidth()
proc getScreenHeight*(): cint = getRenderHeight()
proc pixelDensity*(): cfloat = max(0.1f, SDL_GetWindowPixelDensity(window))
proc getWindowScaleDPI*(): RlVector2 =
  let scale = SDL_GetWindowDisplayScale(window)
  RlVector2(x: scale, y: scale)
proc isWindowResized*(): bool =
  let w = getRenderWidth()
  let h = getRenderHeight()
  let scale = SDL_GetWindowDisplayScale(window)
  if w > 0 and h > 0 and (w != lastW or h != lastH or scale != lastScale):
    lastW = w
    lastH = h
    lastScale = scale
    return true

proc setImeArea*(x, y, w, h: cint) =
  let density = pixelDensity()
  let next = [cint(round(cfloat(x) / density)), cint(round(cfloat(y) / density)),
    max(1.cint, cint(round(cfloat(w) / density))), max(1.cint, cint(round(cfloat(h) / density)))]
  if next != imeArea:
    var rect = SdlRect(x: next[0], y: next[1], w: next[2], h: next[3])
    if SDL_SetTextInputArea(window, addr rect, 0): imeArea = next

proc cancelComposition*() = discard SDL_ClearComposition(window)

proc native(texture: RlTexture2D): ptr SdlTexture {.inline.} = cast[ptr SdlTexture](texture.id)
proc makeTexture(w, h, access: cint): RlTexture2D =
  RlTexture2D(id: cast[uint](SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, access, w, h)),
              width: w, height: h)
proc unloadTexture*(texture: RlTexture2D) = SDL_DestroyTexture(texture.native())
proc loadRenderTexture*(w, h: cint): RlRenderTexture2D =
  RlRenderTexture2D(texture: makeTexture(w, h, SDL_TEXTUREACCESS_TARGET))
proc unloadRenderTexture*(target: RlRenderTexture2D) = unloadTexture(target.texture)
proc isRenderTextureValid*(target: RlRenderTexture2D): bool = target.texture.id != 0
proc setTextureFilter*(texture: RlTexture2D, filter: cint) =
  discard SDL_SetTextureScaleMode(texture.native(),
    if filter == TEXTURE_FILTER_POINT: SDL_SCALEMODE_NEAREST else: SDL_SCALEMODE_LINEAR)
proc genImageColor*(w, h: cint, color: RlColor): RlImage =
  let pixels = cast[ptr UncheckedArray[RlColor]](alloc(int(w) * int(h) * sizeof(RlColor)))
  for i in 0 ..< int(w) * int(h): pixels[i] = color
  RlImage(data: pixels, width: w, height: h, mipmaps: 1, format: PIXELFORMAT_UNCOMPRESSED_R8G8B8A8)
proc unloadImage*(image: RlImage) = dealloc(image.data)
proc loadTextureFromImage*(image: RlImage): RlTexture2D =
  result = makeTexture(image.width, image.height, SDL_TEXTUREACCESS_STATIC)
  if result.id != 0 and not SDL_UpdateTexture(result.native(), nil, image.data, image.width * 4):
    unloadTexture(result)
    result = RlTexture2D()
proc updateTextureRec*(texture: RlTexture2D, rect: RlRectangle, pixels: pointer) =
  var area = SdlRect(x: cint(rect.x), y: cint(rect.y), w: cint(rect.width), h: cint(rect.height))
  discard SDL_UpdateTexture(texture.native(), addr area, pixels, area.w * 4)

proc rlDrawRenderBatchActive*() = discard # SDL flushes queued users when a texture is updated or destroyed.
proc setInkBlendSdl*(ink: bool) = writingInk = ink
proc setScissorSdl*(x, y, w, h: cint) =
  var rect = SdlRect(x: x, y: y, w: w, h: h)
  discard SDL_SetRenderClipRect(renderer, addr rect)
proc rlDisableScissorTest*() = discard SDL_SetRenderClipRect(renderer, nil)
proc beginTextureMode*(target: RlRenderTexture2D) =
  discard SDL_SetRenderTarget(renderer, target.texture.native())
  targetActive = true
  writingInk = false
proc endTextureMode*() =
  discard SDL_SetRenderTarget(renderer, nil)
  targetActive = false
proc beginDrawing*() = frameStart = SDL_GetTicksNS()
proc endDrawing*() =
  discard SDL_RenderPresent(renderer)
  if not hasVsync:
    let elapsed = (SDL_GetTicksNS() - frameStart) div 1_000_000
    if elapsed < 16: SDL_Delay(cuint(16 - elapsed))

proc setDrawColor(color: RlColor) =
  discard SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a)
proc clearBackground*(color: RlColor) =
  setDrawColor(color)
  discard SDL_RenderClear(renderer)
  if targetActive: maskValid = true

proc drawRectangle*(x, y, w, h: cint, color: RlColor) =
  if w <= 0 or h <= 0: return
  var rect = SdlFRect(x: cfloat(x), y: cfloat(y), w: cfloat(w), h: cfloat(h))
  if targetActive and not writingInk:
    # The editor fills are opaque RGB with zero ink coverage.
    discard SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE)
    setDrawColor(RlColor(r: color.r, g: color.g, b: color.b, a: 0))
  else:
    discard SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND)
    setDrawColor(color)
  discard SDL_RenderFillRect(renderer, addr rect)
proc drawRectangleLines*(x, y, w, h: cint, color: RlColor) =
  var rect = SdlFRect(x: cfloat(x), y: cfloat(y), w: cfloat(w), h: cfloat(h))
  discard SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND)
  setDrawColor(color)
  discard SDL_RenderRect(renderer, addr rect)
proc drawTriangle*(a, b, c: RlVector2, color: RlColor) =
  let col = SdlFColor(r: float32(color.r) / 255, g: float32(color.g) / 255,
                      b: float32(color.b) / 255, a: float32(color.a) / 255)
  var vertices = [SdlVertex(position: SdlPoint(x: a.x, y: a.y), color: col),
                  SdlVertex(position: SdlPoint(x: b.x, y: b.y), color: col),
                  SdlVertex(position: SdlPoint(x: c.x, y: c.y), color: col)]
  discard SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND)
  discard SDL_RenderGeometry(renderer, nil, addr vertices[0], 3, nil, 0)

proc drawTexture(t: RlTexture2D, source, dest: RlRectangle, tint: RlColor, blend: cuint) =
  let tex = t.native()
  if tex == nil: return
  var src = SdlFRect(x: source.x, y: source.y, w: source.width, h: source.height)
  var dst = SdlFRect(x: dest.x, y: dest.y, w: dest.width, h: dest.height)
  if not SDL_SetTextureBlendMode(tex, blend):
    discard SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND)
    if targetActive: maskValid = false
  discard SDL_SetTextureColorMod(tex, tint.r, tint.g, tint.b)
  discard SDL_SetTextureAlphaMod(tex, tint.a)
  discard SDL_RenderTexture(renderer, tex, addr src, addr dst)
proc drawTexturePro*(texture: RlTexture2D, source, dest: RlRectangle, origin: RlVector2,
                     rotation: cfloat, tint: RlColor) =
  # The shared glyph and picture paths use an unrotated, top-left rectangle.
  drawTexture(texture, source, dest, tint,
    if targetActive and not writingInk: imageBlend else: SDL_BLENDMODE_BLEND)
proc copyFrameSdl*(texture: RlTexture2D, src, dst: RlRectangle) =
  drawTexture(texture, src, dst, RlColor(r: 255, g: 255, b: 255, a: 255), SDL_BLENDMODE_NONE)
proc drawCursorInkSdl*(texture: RlTexture2D, src, dst: RlRectangle) =
  if maskValid:
    drawTexture(texture, src, dst, RlColor(a: 255), SDL_BLENDMODE_BLEND)
proc canDrawCursorInkSdl*(): bool = maskValid

proc getFontDefault*(): RlFont = RlFont(baseSize: 8)
proc isFontValid*(font: RlFont): bool = font.baseSize > 0
proc getGlyphInfo*(font: RlFont, cp: cint): RlGlyphInfo = RlGlyphInfo(advanceX: 8)
proc getGlyphAtlasRec*(font: RlFont, cp: cint): RlRectangle = RlRectangle(width: 8)
proc drawTextCodepoint*(font: RlFont, codepoint: cint, pos: RlVector2, size: cfloat, tint: RlColor) =
  var text = [if codepoint in 32.cint .. 126.cint: char(codepoint) else: '?', '\0']
  setDrawColor(tint)
  discard SDL_RenderDebugText(renderer, pos.x, pos.y, cast[cstring](addr text[0]))

proc getClipboardText*(): cstring =
  let text = SDL_GetClipboardText()
  clipboardText = if text == nil: "" else: $text
  SDL_free(cast[pointer](text))
  return clipboardText.cstring
proc setClipboardText*(text: cstring) = discard SDL_SetClipboardText(text)
