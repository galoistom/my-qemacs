# Quick Emacs (QEmacs)

This is `my-qemacs`, an experimental fork of [QEmacs](https://github.com/qemacs/qemacs),
a small UNIX editor with Emacs-style commands and key bindings. The fork adds:

- [Ido-style minibuffer completion](notes/ido-mode.md): type to filter, press
  `C-o` to show candidates, and use `C-s` / `C-r` to cycle through them.
- [s7 Scheme scripting](S7_SCHEME.md): a REPL, editor commands and hooks, and
  an [example configuration](examples/init.scm).
- An experimental Raylib frontend (`qegui`), built separately from the
  terminal editor and the X11 frontend.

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

- X11 support. Supports multiple proportional fonts at the same time
(like XEmacs). X Input methods supported. Xft extension supported for
anti-aliased font display.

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
whether static s7, plugin loading, X11, and Tree-sitter are enabled. After
configuration, `make help` shows the current settings and build targets.

- **s7 Scheme (static):** run `./configure --enable-s7`, then `make qe`.
  The default build does not include s7. With plugin loading enabled, use
  `make install-s7-plugin` to build and install the optional plugin in `~/.qe`
  instead. See [the s7 guide](S7_SCHEME.md) for setup and examples.
- **X11:** run `./configure --enable-x11`, then `make xqe`.
- **Experimental Raylib frontend:** with Nim and Raylib installed, run
  `make qegui` after configuration. It does not require `--enable-x11`.

Run `make` to build all configured default targets, or `make install` to
install them under the configured prefix (`/usr/local` by default). The
terminal end-to-end tests are available via `make test-ido` and `make test-s7`.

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
