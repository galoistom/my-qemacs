## Compile-time choice of desktop drawing backend. The editor bridge and
## glyph cache are shared; each platform has its own event handling.
when defined(qeSdl):
  import sdl_backend
  export sdl_backend
else:
  import raylib_ffi
  export raylib_ffi
