{.pragma: rlImport, header: "raylib.h".}
{.pragma: rlglImport, header: "rlgl.h".}

type
  RlVector2* {.importc: "Vector2", rlImport, bycopy.} = object
    x*: cfloat
    y*: cfloat

  RlColor* {.importc: "Color", rlImport, bycopy.} = object
    r*: uint8
    g*: uint8
    b*: uint8
    a*: uint8

  RlRectangle* {.importc: "Rectangle", rlImport, bycopy.} = object
    x*: cfloat
    y*: cfloat
    width*: cfloat
    height*: cfloat

  RlTexture2D* {.importc: "Texture2D", rlImport, bycopy.} = object
    id*: cuint
    width*: cint
    height*: cint
    mipmaps*: cint
    format*: cint

  RlRenderTexture2D* {.importc: "RenderTexture2D", rlImport, bycopy.} = object
    id*: cuint
    texture*: RlTexture2D
    depth*: RlTexture2D

  RlShader* {.importc: "Shader", rlImport, bycopy.} = object
    id*: cuint

  RlImage* {.importc: "Image", rlImport, bycopy.} = object
    data*: pointer
    width*: cint
    height*: cint
    mipmaps*: cint
    format*: cint

  RlGlyphInfo* {.importc: "GlyphInfo", rlImport, bycopy.} = object
    value*: cint
    offsetX*: cint
    offsetY*: cint
    advanceX*: cint
    image*: RlImage

  RlFont* {.importc: "Font", rlImport, bycopy.} = object
    baseSize*: cint
    glyphCount*: cint
    glyphPadding*: cint
    texture*: RlTexture2D
    recs*: ptr RlRectangle
    glyphs*: ptr RlGlyphInfo

const
  FLAG_VSYNC_HINT* = 0x00000040'u32
  FLAG_WINDOW_RESIZABLE* = 0x00000004'u32
  FLAG_WINDOW_HIGHDPI* = 0x00002000'u32

  LOG_WARNING* = 4.cint
  LOG_ERROR* = 5.cint

  TEXTURE_FILTER_POINT* = 0.cint
  TEXTURE_FILTER_BILINEAR* = 1.cint
  PIXELFORMAT_UNCOMPRESSED_R8G8B8A8* = 7.cint

  KEY_NULL* = 0.cint
  KEY_APOSTROPHE* = 39.cint
  KEY_COMMA* = 44.cint
  KEY_MINUS* = 45.cint
  KEY_PERIOD* = 46.cint
  KEY_SLASH* = 47.cint
  KEY_ZERO* = 48.cint
  KEY_NINE* = 57.cint
  KEY_SEMICOLON* = 59.cint
  KEY_EQUAL* = 61.cint
  KEY_A* = 65.cint
  KEY_C* = 67.cint
  KEY_Q* = 81.cint
  KEY_V* = 86.cint
  KEY_Z* = 90.cint
  KEY_LEFT_BRACKET* = 91.cint
  KEY_BACKSLASH* = 92.cint
  KEY_RIGHT_BRACKET* = 93.cint
  KEY_GRAVE* = 96.cint
  KEY_SPACE* = 32.cint
  KEY_ESCAPE* = 256.cint
  KEY_ENTER* = 257.cint
  KEY_TAB* = 258.cint
  KEY_BACKSPACE* = 259.cint
  KEY_INSERT* = 260.cint
  KEY_DELETE* = 261.cint
  KEY_RIGHT* = 262.cint
  KEY_LEFT* = 263.cint
  KEY_DOWN* = 264.cint
  KEY_UP* = 265.cint
  KEY_PAGE_UP* = 266.cint
  KEY_PAGE_DOWN* = 267.cint
  KEY_HOME* = 268.cint
  KEY_END* = 269.cint
  KEY_CAPS_LOCK* = 280.cint
  KEY_SCROLL_LOCK* = 281.cint
  KEY_NUM_LOCK* = 282.cint
  KEY_PRINT_SCREEN* = 283.cint
  KEY_PAUSE* = 284.cint
  KEY_F1* = 290.cint
  KEY_F12* = 301.cint
  KEY_KP_0* = 320.cint
  KEY_KP_9* = 329.cint
  KEY_KP_DECIMAL* = 330.cint
  KEY_KP_DIVIDE* = 331.cint
  KEY_KP_MULTIPLY* = 332.cint
  KEY_KP_SUBTRACT* = 333.cint
  KEY_KP_ADD* = 334.cint
  KEY_KP_ENTER* = 335.cint
  KEY_KP_EQUAL* = 336.cint
  KEY_LEFT_SHIFT* = 340.cint
  KEY_LEFT_CONTROL* = 341.cint
  KEY_LEFT_ALT* = 342.cint
  KEY_LEFT_SUPER* = 343.cint
  KEY_RIGHT_SHIFT* = 344.cint
  KEY_RIGHT_CONTROL* = 345.cint
  KEY_RIGHT_ALT* = 346.cint
  KEY_RIGHT_SUPER* = 347.cint
  KEY_KB_MENU* = 348.cint

  MOUSE_BUTTON_LEFT* = 0.cint
  MOUSE_BUTTON_RIGHT* = 1.cint
  MOUSE_BUTTON_MIDDLE* = 2.cint

proc setConfigFlags*(flags: cuint) {.importc: "SetConfigFlags", rlImport.}
proc initWindow*(width, height: cint, title: cstring) {.importc: "InitWindow", rlImport.}
proc isWindowReady*(): bool {.importc: "IsWindowReady", rlImport.}
proc closeWindow*() {.importc: "CloseWindow", rlImport.}
proc windowShouldClose*(): bool {.importc: "WindowShouldClose", rlImport.}
proc isWindowResized*(): bool {.importc: "IsWindowResized", rlImport.}
proc isWindowFocused*(): bool {.importc: "IsWindowFocused", rlImport.}
proc getScreenWidth*(): cint {.importc: "GetScreenWidth", rlImport.}
proc getScreenHeight*(): cint {.importc: "GetScreenHeight", rlImport.}
proc getRenderWidth*(): cint {.importc: "GetRenderWidth", rlImport.}
proc getRenderHeight*(): cint {.importc: "GetRenderHeight", rlImport.}
proc getWindowScaleDPI*(): RlVector2 {.importc: "GetWindowScaleDPI", rlImport.}
proc getCurrentMonitor*(): cint {.importc: "GetCurrentMonitor", rlImport.}
proc getMonitorRefreshRate*(monitor: cint): cint {.importc: "GetMonitorRefreshRate", rlImport.}
proc setExitKey*(key: cint) {.importc: "SetExitKey", rlImport.}
proc setTargetFPS*(fps: cint) {.importc: "SetTargetFPS", rlImport.}
proc setTraceLogLevel*(logLevel: cint) {.importc: "SetTraceLogLevel", rlImport.}
proc enableEventWaiting*() {.importc: "EnableEventWaiting", rlImport.}
proc disableEventWaiting*() {.importc: "DisableEventWaiting", rlImport.}
proc waitTime*(seconds: cdouble) {.importc: "WaitTime", rlImport.}
proc getTime*(): cdouble {.importc: "GetTime", rlImport.}
proc pollInputEvents*() {.importc: "PollInputEvents", rlImport.}

proc beginDrawing*() {.importc: "BeginDrawing", rlImport.}
proc endDrawing*() {.importc: "EndDrawing", rlImport.}
proc clearBackground*(color: RlColor) {.importc: "ClearBackground", rlImport.}
proc beginTextureMode*(target: RlRenderTexture2D) {.importc: "BeginTextureMode", rlImport.}
proc endTextureMode*() {.importc: "EndTextureMode", rlImport.}

proc loadRenderTexture*(width, height: cint): RlRenderTexture2D {.importc: "LoadRenderTexture", rlImport.}
proc unloadRenderTexture*(target: RlRenderTexture2D) {.importc: "UnloadRenderTexture", rlImport.}
proc isRenderTextureValid*(target: RlRenderTexture2D): bool {.importc: "IsRenderTextureValid", rlImport.}
proc drawTexturePro*(texture: RlTexture2D, source, dest: RlRectangle, origin: RlVector2, rotation: cfloat, tint: RlColor) {.importc: "DrawTexturePro", rlImport.}
proc setTextureFilter*(texture: RlTexture2D, filter: cint) {.importc: "SetTextureFilter", rlImport.}
proc genImageColor*(width, height: cint, color: RlColor): RlImage {.importc: "GenImageColor", rlImport.}
proc unloadImage*(image: RlImage) {.importc: "UnloadImage", rlImport.}
proc loadTextureFromImage*(image: RlImage): RlTexture2D {.importc: "LoadTextureFromImage", rlImport.}
proc unloadTexture*(texture: RlTexture2D) {.importc: "UnloadTexture", rlImport.}
proc updateTextureRec*(texture: RlTexture2D, rect: RlRectangle, pixels: pointer) {.importc: "UpdateTextureRec", rlImport.}

proc drawRectangle*(posX, posY, width, height: cint, color: RlColor) {.importc: "DrawRectangle", rlImport.}
proc drawRectangleLines*(posX, posY, width, height: cint, color: RlColor) {.importc: "DrawRectangleLines", rlImport.}

proc getFontDefault*(): RlFont {.importc: "GetFontDefault", rlImport.}
proc isFontValid*(font: RlFont): bool {.importc: "IsFontValid", rlImport.}
proc drawTextCodepoint*(font: RlFont, codepoint: cint, position: RlVector2, fontSize: cfloat, tint: RlColor) {.importc: "DrawTextCodepoint", rlImport.}
proc getGlyphInfo*(font: RlFont, codepoint: cint): RlGlyphInfo {.importc: "GetGlyphInfo", rlImport.}
proc getGlyphAtlasRec*(font: RlFont, codepoint: cint): RlRectangle {.importc: "GetGlyphAtlasRec", rlImport.}

proc getKeyPressed*(): cint {.importc: "GetKeyPressed", rlImport.}
proc getCharPressed*(): cint {.importc: "GetCharPressed", rlImport.}
proc isKeyDown*(key: cint): bool {.importc: "IsKeyDown", rlImport.}
proc isKeyPressed*(key: cint): bool {.importc: "IsKeyPressed", rlImport.}
proc isKeyPressedRepeat*(key: cint): bool {.importc: "IsKeyPressedRepeat", rlImport.}

proc isMouseButtonPressed*(button: cint): bool {.importc: "IsMouseButtonPressed", rlImport.}
proc isMouseButtonReleased*(button: cint): bool {.importc: "IsMouseButtonReleased", rlImport.}
proc isMouseButtonDown*(button: cint): bool {.importc: "IsMouseButtonDown", rlImport.}
proc getMousePosition*(): RlVector2 {.importc: "GetMousePosition", rlImport.}
proc getMouseDelta*(): RlVector2 {.importc: "GetMouseDelta", rlImport.}
proc getMouseWheelMove*(): cfloat {.importc: "GetMouseWheelMove", rlImport.}

proc getClipboardText*(): cstring {.importc: "GetClipboardText", rlImport.}
proc setClipboardText*(text: cstring) {.importc: "SetClipboardText", rlImport.}
proc fileExists*(fileName: cstring): bool {.importc: "FileExists", rlImport.}

proc beginScissorMode*(x, y, width, height: cint) {.importc: "BeginScissorMode", rlImport.}
proc endScissorMode*() {.importc: "EndScissorMode", rlImport.}
proc drawTriangle*(a, b, c: RlVector2, color: RlColor) {.importc: "DrawTriangle", rlImport.}
proc rlEnableScissorTest*() {.importc: "rlEnableScissorTest", rlglImport.}
proc rlDisableScissorTest*() {.importc: "rlDisableScissorTest", rlglImport.}
proc rlScissor*(x, y, width, height: cint) {.importc: "rlScissor", rlglImport.}
proc rlDrawRenderBatchActive*() {.importc: "rlDrawRenderBatchActive", rlglImport.}
proc rlDisableColorBlend*() {.importc: "rlDisableColorBlend", rlglImport.}
proc rlEnableColorBlend*() {.importc: "rlEnableColorBlend", rlglImport.}
proc rlGetShaderIdDefault*(): cuint {.importc: "rlGetShaderIdDefault", rlglImport.}
proc loadShaderFromMemory*(vertex, fragment: cstring): RlShader {.importc: "LoadShaderFromMemory", rlImport.}
proc unloadShader*(shader: RlShader) {.importc: "UnloadShader", rlImport.}
proc beginShaderMode*(shader: RlShader) {.importc: "BeginShaderMode", rlImport.}
proc endShaderMode*() {.importc: "EndShaderMode", rlImport.}
proc rlSetBlendMode*(mode: cint) {.importc: "rlSetBlendMode", rlglImport.}
proc rlSetBlendFactorsSeparate*(srcRgb, dstRgb, srcAlpha, dstAlpha, eqRgb, eqAlpha: cint)
  {.importc: "rlSetBlendFactorsSeparate", rlglImport.}

var
  RL_BLEND_ALPHA* {.importc, rlglImport.}: cint
  RL_BLEND_CUSTOM_SEPARATE* {.importc, rlglImport.}: cint
  RL_ZERO* {.importc, rlglImport.}: cint
  RL_ONE* {.importc, rlglImport.}: cint
  RL_SRC_ALPHA* {.importc, rlglImport.}: cint
  RL_ONE_MINUS_SRC_ALPHA* {.importc, rlglImport.}: cint
  RL_FUNC_ADD* {.importc, rlglImport.}: cint
