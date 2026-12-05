import std/os
import backend, qe_ffi, renderer
when defined(qeSdl):
  import sdl_input
else:
  import keymap

proc main() =
  when defined(linux) and not defined(qeSdl):
    # An XWayland launch can inherit the toolkit IM setting but not its XIM
    # equivalent. GLFW reads XMODIFIERS while creating the window.
    if not existsEnv("XMODIFIERS"):
      for module in [getEnv("GTK_IM_MODULE"), getEnv("QT_IM_MODULE")]:
        case module
        of "fcitx", "fcitx5": putEnv("XMODIFIERS", "@im=fcitx")
        of "ibus": putEnv("XMODIFIERS", "@im=ibus")
        else: continue
        break
  when defined(qeSdl):
    if not initSdlWindow(1280, 800, "QEmacs (SDL3 + Nim)"):
      quit(1)
  else:
    setTraceLogLevel(LOG_WARNING)
    setConfigFlags(FLAG_WINDOW_RESIZABLE or FLAG_WINDOW_HIGHDPI or FLAG_VSYNC_HINT)
    initWindow(1280, 800, "QEmacs (Raylib + Nim)")
    if not isWindowReady():
      stderr.writeLine("qegui: failed to initialize Raylib GUI window")
      quit(1)
    setExitKey(KEY_NULL)
    let refresh = getMonitorRefreshRate(getCurrentMonitor())
    setTargetFPS(if refresh >= 30: refresh else: 60.cint)

  var cbs = gRenderer.makeCallbacks()

  let argc = paramCount() + 1
  var args = newSeq[string](argc)
  args[0] = getAppFilename()
  for i in 1 .. paramCount():
    args[i] = paramStr(i)

  var cArgs = allocCStringArray(args)
  let qs = qe_embed_start(cint(argc), cArgs, addr cbs)
  deallocCStringArray(cArgs)

  if qs == nil:
    closeWindow()
    quit(1)

  # Present the initial frame drawn during qe_embed_start.
  gRenderer.presentFrame()

  var prevFocused = isWindowFocused()
  var nextFileCheck = getTime() + 0.5
  var closePrompted = false
  while qe_embed_should_exit(qs) == 0:
    if windowShouldClose():
      if not closePrompted:
        closePrompted = true
        qe_embed_send_special_key(qs, QE_EMBED_KEY_QUIT, 0)
        qe_embed_send_special_key(qs, QE_EMBED_KEY_EXIT, 0)
        if qe_embed_should_exit(qs) != 0:
          break
    else:
      closePrompted = false

    let resized = isWindowResized()
    let reset = when defined(qeSdl): renderResetPending else: false
    if resized or reset:
      let rw = getRenderWidth()
      let rh = getRenderHeight()
      let sizeChanged = rw != gRenderer.renderW or rh != gRenderer.renderH
      let resetFonts = when defined(qeSdl): deviceResetPending else: false
      when defined(qeSdl):
        if resetFonts: gRenderer.resetSdlCaches()
        renderResetPending = false
        deviceResetPending = false
      gRenderer.recreateRenderTexture(rw, rh)
      let fontsChanged = gRenderer.updateFontScale()
      if fontsChanged or resetFonts:
        qe_embed_invalidate_fonts(qs)
      if sizeChanged:
        qe_embed_resize(qs, rw, rh)
      else:
        qe_embed_refresh(qs)

    let focused = isWindowFocused()
    let now = getTime()
    let focusGained = focused and not prevFocused
    if focused != prevFocused:
      prevFocused = focused
      gRenderer.lastInputTime = now
      gRenderer.needsRedraw = true

    # Do not let an already queued 'y' answer a new file-conflict prompt.
    discard processInputs(qs, gRenderer)

    if focused and (focusGained or now >= nextFileCheck) and qe_embed_should_exit(qs) == 0:
      qe_embed_check_active_file(qs, cint(focusGained))
      nextFileCheck = now + 0.5

    # Poll QEmacs timers, bottom halves, and PTY/process I/O (M-x shell, etc.)
    discard qe_embed_poll(qs, 0)
    gRenderer.syncFontSettings(qs)

    gRenderer.presentFrame()

  qe_embed_stop(qs)
  closeWindow()

main()
