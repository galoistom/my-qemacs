# Quick Emacs (QEmacs)

This is `my-qemacs`, an experimental fork of [QEmacs](https://github.com/qemacs/qemacs),
a small UNIX editor with Emacs-style commands and key bindings. The fork adds:

- [Ido-style minibuffer completion](notes/ido-mode.md): candidates appear
  inline as you type, with case-insensitive matching. Use `C-s` / `C-r`
  to cycle or press `C-o` for a searchable popup.
- [s7 Scheme scripting](S7_SCHEME.md): a REPL, editor commands and hooks, and
  an [example configuration](examples/init.scm).
- An experimental Raylib frontend (`qegui`), built separately from the
  terminal editor. This fork no longer includes the native X11 frontend (`xqe`).

## Quick Description

QEmacs is a small text editor targeted at embedded systems or debugging.
Although it is very small, it has some very interesting features that
even big editors lack:

- Full screen editor with an Emacs look and feel with all common Emacs
features: multi-buffer, multi-window, command mode, universal argument,
keyboard macros, config file with C-like syntax, minibuffer with
completion and history.

- Can edit huge files (hundreds of megabytes) without delay, using a
highly optimized internal representation and memory mapping for large
files.

- Full Unicode support, including multi charset handling
(8859-x, UTF8, SJIS, EUC-JP, ...) and bidirectional editing respecting
the Unicode bidi algorithm. Arabic and Indic scripts handling (in
progress). Automatic end of line detection.

- C mode: coloring with immediate update, auto-indent, automatic tags.

- Shell mode: full color VT100 terminal emulation so your shell works
exactly as you expect. Compile mode with colorized error messages,
automatic error message parser jumps to next/previous error, works
with grep too. The shell buffer is a fully functional terminal: you
can run qemacs, vim or even emacs recursively!

- Input methods for most languages, including Chinese (input methods
descriptions come from the Yudit editor).

- Binary and hexadecimal in place editing mode with insertion and
block commands. Unicode hexa editing of UTF-8 files also supported.
Can patch binary files, preserving every byte outside the modified
areas.

- Works on any VT100 terminal without termcap. UTF-8 VT100 support
included with double width glyphs.

- Bitmap images are displayed on graphics displays and as colored text
on text terminals, which is handy when browsing files over an ssh connection.
(QEmacs uses the public domain [`stb_image`](https://github.com/nothings/stb/blob/master/stb_image.h)
package for image parsing.

## Building QEmacs

To build and run the terminal editor:

```sh
./configure
make qe
./qe
```

`./configure --help` lists build options. The configuration summary reports
whether static s7, plugin loading, and Tree-sitter are enabled. After
configuration, `make help` shows the current settings and build targets.

- **s7 Scheme (static):** run `./configure --enable-s7`, then `make qe`.
  The default build does not include s7. With plugin loading enabled, use
  `make install-s7-plugin` to build and install the optional plugin in `~/.qe`
  instead. See [the s7 guide](S7_SCHEME.md) for setup and examples.
- **Experimental Raylib frontend (macOS and Linux):** with Nim, Raylib, and
  FreeType development files installed, run `make qegui` after configuration.
  On macOS it looks for
  Cascadia in the Fonts directories before trying a system monospace font.
  On Linux it uses `fc-match` (Fontconfig), when available, to find Cascadia
  Mono or another monospace font. A `CascadiaMono.ttf` in the working
  directory overrides system discovery; place `CascadiaMonoItalic.ttf`
  alongside it for italic text. On Linux, missing Chinese glyphs are looked
  up in an installed CJK font selected by Fontconfig (for example, Sarasa
  Mono SC or Noto Sans CJK SC). Without a loadable primary font, `qegui`
  falls back to the built-in Raylib font.

  For Powerline and other terminal icons, `qegui` also looks for Symbols Nerd
  Font Mono, Cascadia Mono NF, or Hack Nerd Font Mono. Set
  `QEGUI_ICON_FONT=/path/to/SymbolsNerdFontMono-Regular.ttf` to choose a fallback
  font explicitly. This covers icons present in the font, not color emoji or
  full system font fallback.

  Open a supported image file (such as PNG or JPEG) with `find-file` to view
  it in the editor pane. Image mode preserves the aspect ratio, handles PNG
  transparency, and fits the image to the pane (up to 4×). This is a file
  viewer, not inline images or animation playback. On an X11 desktop, run
  `python3 tests/gui/test_images.py` to smoke-test PNG and JPEG rendering
  (requires Pillow, ImageMagick and xdotool). Use
  `python3 tests/gui/test_cjk_cursor.py` (requires s7 and an installed
  Chinese font) to check fallback and text inside a solid white cursor.
  For Chinese input on Linux/XWayland, select a Chinese input method in
  Fcitx5 or IBus. If the launcher does not export `XMODIFIERS`, `qegui`
  derives it from a recognized `GTK_IM_MODULE` or `QT_IM_MODULE` setting.

To try the parallel SDL3 frontend, install SDL **3.2 or later** (`pkg-config
sdl3`), Nim and FreeType, then run:

```sh
make qegui-sdl
./qegui-sdl path/to/file
# Optionally force the native Wayland driver when testing on Linux:
SDL_VIDEODRIVER=wayland ./qegui-sdl path/to/file
```

This does not replace `qegui` or change the desktop launcher. Both frontends
use the same `~/.qe/init.scm`, font settings, editor and shell. SDL handles
committed UTF-8 text separately from shortcut keys and shows composition
at the caret; the input method still handles the candidate list. Set
`QEGUI_SDL_DEBUG=1` to print the selected video driver. The X11 GUI tests
can be rerun against it with `QE_GUI_TEST_BINARY=./qegui-sdl`.

`qegui` does not flash the window on a bell. Use `M-[` to enlarge text,
`M-]` to shrink it, or hold `Ctrl` while scrolling up or down. Reset with `Ctrl+0` on Linux or the Command
shortcut modifier plus `0` on macOS (left Option or right Command).
On Linux both Alt keys send Emacs Meta (`M-`) and Super remains a desktop
modifier. On macOS the existing left-side swap stays in place: left Command
and right Option send Meta.

Zoom is configurable in `~/.qe/init.scm` when s7 is enabled:

```scheme
(qe-set-var "gui-font-size" 18)     ; base size and reset target (default 15)
(qe-set-var "gui-font-zoom-step" 1) ; per key or Ctrl-wheel step (default 2)

(qe-bind "f8" "gui-zoom-in")
(qe-bind "f9" "gui-zoom-out")
(qe-bind "f10" "gui-zoom-reset")
```

The commands are also available via `M-x`. The global defaults are `M-[`
for zoom in, `M-]` for zoom out, and `C-0` to reset (the macOS reset shortcut
also dispatches `C-0`). To swap the bracket shortcuts in `init.scm`:

```scheme
(when (qe-get-var "gui-font-size")
  (qe-bind "M-[" "gui-zoom-out")
  (qe-bind "M-]" "gui-zoom-in"))
```

Mode-specific bindings take precedence (for example, C mode uses `M-[` /
`M-]` for conditional navigation). Use the optional mode argument to `qe-bind` to
change a mode-local binding, or `qe-unbind` to remove an old global shortcut.
Full-screen shell programs may capture keyboard shortcuts; Ctrl-wheel still
zooms. `gui-current-font-size` is read-only and excludes DPI scaling.

Set font files and the optional white cursor trail in the same `init.scm`:

```scheme
(qe-set-var "gui-font-file" "~/.local/share/fonts/CascadiaMono.ttf")
(qe-set-var "gui-italic-font-file" "~/.local/share/fonts/CascadiaMonoItalic.ttf")
(qe-set-var "gui-icon-font-file" "~/.local/share/fonts/SymbolsNerdFontMono-Regular.ttf")
(qe-set-var "gui-cursor-trail" 280)        ; decay duration in ms (0–2000); 0 disables it
(qe-set-var "gui-cursor-trail-threshold" 1) ; minimum jump in cells (0–32)
(qe-set-var "gui-cursor-opacity" 255)      ; 255 = solid, 0 = outline only
```

Use scalable font files (not family names). Empty or unusable paths fall
back to automatic selection; when a regular font is explicitly selected and
no italic face is specified, the regular face is used for italic text too.
`gui-icon-font-file` takes priority over `QEGUI_ICON_FONT`. Face changes are
applied without a restart when set in the running editor. The example init
opts into the global Kitty-style 4-corner cursor trail across panes and the
minibuffer; without a setting it is off. The caret always snaps to the real
insertion point while the thick 4-corner trail catches up exponentially.
`M-x eval-buffer` evaluates `.scm` buffers with s7. Use `M-x s7-eval-region`
to re-evaluate just the lines that changed instead of re-running the whole init.

While `qegui` is focused, it checks the active file for disk changes about
twice a second and reloads it if the buffer has no unsaved edits. When you
return focus to a modified buffer, a conflicting disk change is offered for
review instead of overwriting your edits.

`M-x shell` closes its buffer and returns to the previous buffer when the
shell exits normally. Compilation and shell command output remain available.
Even in a full-screen terminal program, `C-j` (including `C-j b`), `M-x`,
and `C-c` are handled by the editor. `C-c C-c` sends a single Ctrl-C byte
to the PTY (normally an interrupt to the foreground program).

Run `make` to build all configured default targets, or `make install` to
install them under the configured prefix (`/usr/local` by default). The
terminal end-to-end tests are available via `make test-ido`, `make test-s7`,
and `make test-shell`.

## QEmacs Documentation

Read the file [qe-doc.html](qe-doc.html).

## Licensing

QEmacs is released under the MIT license.
(read the accompanying [LICENSE](LICENSE) file).

## Contributing to QEmacs

QEmacs official repository is available on [Github](https://github.com/qemacs/qemacs).
You are welcome to contribute by opening an issue or submitting a Pull Request. Older discussions are archived on the  [qemacs-devel](https://lists.nongnu.org/mailman/listinfo/qemacs-devel) mailing list.

## Authors

QEmacs was started in 2000. The initial version was developped by
Fabrice Bellard and Charlie Gordon, who since then, has been maintaining
and extending it.
