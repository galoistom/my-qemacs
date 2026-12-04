# s7 Scheme support

QEmacs can be extended with the [s7](https://ccrma.stanford.edu/software/s7/)
Scheme interpreter.  There are two ways to get it:

* **optional plugin** — the default `qe` build does not include s7.
  Build and install the plugin separately; if plugin loading is enabled,
  `~/.qe/s7bridge.so` is `dlopen`ed at start up;
* **static** — `./configure --enable-s7` compiles the same sources into `qe`,
  so there is no shared object to build, install or keep in sync.

Either way the bridge registers the Scheme commands, the `*scheme*` REPL, the
editor hooks and fifty-one `qe-*` primitives.

Scheme code can drive the editor (insert, search, replace, switch buffers,
run any built-in command) and Scheme procedures can be registered as native
QEmacs commands that appear in `M-x` completion and can be bound to keys.

The build and test instructions below cover the terminal editor (`qe`).
The tiny build (`tqe`) does not include s7.

## Architecture

s7 is vendored unmodified (`plugins/s7/vendor/s7.c`, version 11.9, BSD-0,
zero patches, checksums in `vendor/UPSTREAM.txt`) and is compiled into either
the plugin or the editor itself.  Everything the bridge needs comes from the public s7 API:
`s7_call_with_catch`, `s7_open_output_function`, `s7_set_begin_hook`,
`s7_register_*`.  Upgrading s7 means replacing `s7.c`/`s7.h`.

| layer | file | content |
|---|---|---|
| L0 | `plugins/s7/qe_s7.c` | module entry, lazy `s7_init()`, output ports, error capture, interruption, the `s7-*` commands, `--s7-load`/`--s7-eval` |
| L1 | `plugins/s7/qe_s7_cmd.c` | `qe-cmd`, `qe-define-command`, `qe-bind`, `qe-unbind`, `qe-key-binding` |
| L2 | `plugins/s7/qe_s7_prim.c` | editor primitives: cursor, text, buffers, modes, variables, styles, async |
| L2 | `plugins/s7/qe_s7_hooks.c` | `qe-add-hook`, `qe-remove-hook`, `qe-hooks`, the `.scm` config loaders and the restricted `.qerc.scm` environment |
| REPL | `plugins/s7/qe_s7_repl.c` | the `*scheme*` interaction buffer and its mode `Scheme-REPL` |
| L3 | `plugins/s7/lib/qe-core.scm` | `define-macro` control macros, the configuration DSL and the short aliases |

The C ↔ Scheme contract is frozen in `plugins/s7/qe_s7_internal.h`;
`qe_module_init()` refuses to initialise a plugin whose `QE_VERSION` or
struct sizes do not match the running `qe`.

Scheme output never reaches the terminal.  The interpreter's stdout and
stderr ports are redirected to memory buffers which are drained into the
`*messages*` buffer, or into `*scheme*` while the REPL evaluates.  Errors
become `file:line: s7: message` records in `*errors*` (plus the stack trace)
and a status line message.  A broken script can therefore never corrupt the
TTY display and never writes to the process `stderr`.

## Build and install

### Optional plugin (no core rebuild)

```sh
make s7-plugin          # builds plugins/s7/s7bridge.so
make install-s7-plugin  # also installs ~/.qe/s7bridge.so, ~/.qe/qe-core.scm
make test-s7            # headless end-to-end cases, tests/s7/run.sh
```

`plugins/s7/Makefile` also works stand alone (`make -C plugins/s7`,
`make -C plugins/s7 install`).  `vendor/s7.o` is cached, so recompiling one
glue file takes well under a second.  The plugin build produces no warnings.

`qe` loads every `*.so` found in its resource path (the current directory
when it is started as `./qe`, then `~/.qe`, then the QEmacs data
directories), so installing is all that is needed.
`plugins/s7/lib/qe-core.scm` is installed next to the plugin as
`~/.qe/qe-core.scm` and is found on the same path.

### Static (recommended: nothing to install or keep in sync)

```sh
./configure --enable-s7   # off by default; ignored by the tiny build
make qe
```

This compiles `plugins/s7/qe_s7*.o` and `plugins/s7/vendor/s7.o` into `qe`
and registers the module through the generated `qe_modules.c`, exactly like
the built-in modes.  `qe-core.scm` is still read from the resource path, so
install it (or copy it next to the binary) if you want the L3 standard
library:

```sh
install -d ~/.qe && install -m 644 plugins/s7/lib/qe-core.scm ~/.qe/
```

The static build defines the `qe_s7_builtin_marker` symbol; a dynamically
loaded `s7bridge.so` checks for it and stays completely inert, so an old
`~/.qe/s7bridge.so` left over from a plugin installation is harmless and can
be removed.  `tqe` never contains s7 code (`--tiny-only` forces the option
off and the objects are built only for non-tiny targets).

`make test-s7` and `tests/s7/run.sh` detect the static build (`nm -D ./qe`)
and skip the plugin copy, so the same test suite covers both layouts.

Build time: `vendor/s7.c` is a single 4.2 MB translation unit, so it takes
about 30 s to compile with `-O2` and cannot be parallelised by `make -j`.
It is only rebuilt after `make clean` or when `s7.c`/`s7.h` change; touching
`qe.h` or `config.h` rebuilds just the five glue files (about 4 s). For a
faster build use

```sh
make qe S7_OPT=-O1     # ~20 s instead of ~30 s for the s7 object
```

(the same knob exists in `plugins/s7/Makefile`).

`qe.h` changes the ABI.  With the plugin layout, rebuild it after modifying
`qe.h`; a stale `s7bridge.so` is rejected with

```text
s7bridge: version mismatch (built for 6.5.2, running ...), rebuild with make s7-plugin
```

The interpreter is freed when `qe` exits with `--free-all` (in the plugin
layout also on a plain process exit, through a `dlclose` destructor).

## Quick start

Write `~/.qe/init.scm`.  It is loaded at start up, after `qe-core.scm`, so
the macros and aliases below are already available.  A complete, commented
example modelled on a real Emacs `simple.el` is in
[`examples/init.scm`](examples/init.scm): variables, Dracula-ish colours,
the `C-c w` window prefix tree, per-mode settings, a `before-save`
whitespace trimmer and a custom `duplicate-line` command.  Copy it with

```sh
install -d ~/.qe
install -m 644 plugins/s7/lib/qe-core.scm ~/.qe/   # the standard library
install -m 644 examples/init.scm ~/.qe/init.scm    # the configuration
```


```scheme
;; ~/.qe/init.scm -- run once when qe starts (no qescript wrapper needed)

;; --- settings -----------------------------------------------------------
(set-var! 'tab-width 4)
(set-var! 'fill-column 72)
(set-style! 'comment "color" "#336699")
(define-color! 'my-green "#00ff00")

;; --- commands ----------------------------------------------------------
;; define-command also defines the procedure, so it can be used as a hook
(define-command (insert-separator)
  "Insert a rule at point"
  #:spec ""
  (insert (make-string 72 #\-) "\n"))

(define-command (trim-trailing-blanks)
  "Drop trailing blanks and empty lines, keep one final newline"
  #:spec ""
  (save-excursion                       ; point and mark come back
    (let loop ((n (point-max)))
      (if (> n 0)
          (let ((ch (buffer-string (- n 1) n)))
            (if (member ch (list " " "\t" "\n"))
                (begin (delete-region (- n 1) n) (loop (- n 1)))))))
    (goto-char (point-max))
    (insert "\n")))

;; --- key bindings ------------------------------------------------------
(global-set-key "C-c s" 'insert-separator)          ; every mode
(local-set-key "C-c t" 'trim-trailing-blanks "C")   ; C mode only

;; --- hooks -------------------------------------------------------------
(add-hook! 'before-save trim-trailing-blanks)
(add-hook! 'after-save (lambda () (message "saved")))

;; per-mode settings: the callback tests the mode, hooks are global
(when-mode "C" (set-var! 'tab-width 8))

;; work on another buffer without disturbing the current one
(with-current-buffer "*notes*"
  (insert "started at line " (number->string (line-number)) "\n"))
```

`M-x scheme-repl` creates or raises the `*scheme*` buffer (splitting the
window if needed); it is a normal QEmacs buffer in `Scheme-REPL` mode, so
you can edit, copy and save from it.

`M-x s7-eval` evaluates one expression typed in the minibuffer and shows the
result on the status line; a prefix argument inserts the result at point.
`M-x s7-load` loads a file, `M-x s7-eval-region`, `s7-eval-buffer` and
`s7-eval-last-sexp` evaluate existing text (prefix: replace the text with
its value).  Errors go to `*errors*`, not to the terminal.

From the shell:

```sh
./qe --s7-load ~/.qe/init.scm
./qe --s7-eval '(qe-message (number->string (+ 1 2)))'
./qe file.c +load extra-config.scm
```

`--s7-load FILE` and `--s7-eval EXPR` are the s7 options: they are queued
until a window exists and then evaluated immediately, which makes them usable
in batch scripts.  `+load FILE` from the command line dispatches on the file
extension, so `+load foo.scm` reaches this same loader.  `+eval` is *not*
Scheme: it evaluates a qescript expression and is unchanged.

## API reference

Everything below is what the plugin really defines.  Names starting with
`qe--` are internal helpers of the bridge and are not part of the API.

### Cursor, lines and characters

| primitive | returns |
|---|---|
| `(qe-point)` | current point, as a byte offset (`0 .. point-max`) |
| `(qe-point-max)` | buffer size in bytes |
| `(qe-goto-char pos)` | new point, clamped to the buffer |
| `(qe-mark)` | mark (region start) offset |
| `(qe-set-mark [pos])` | new mark; `pos` defaults to point |
| `(qe-line-number [pos])` | 1-based line number |
| `(qe-column-number [pos])` | 0-based character column |
| `(qe-bol [pos])` | offset of the beginning of the line, point does not move |
| `(qe-eol [pos])` | offset of the end of the line, point does not move |
| `(qe-goto-line line [col])` | new point; `line` is 1-based, `col` 0-based |
| `(qe-char-after [pos])` | Unicode code point at `pos`, `#f` at end of buffer |

### Text and search

| primitive | returns |
|---|---|
| `(qe-buffer-string [start end])` | UTF-8 string of `[start, end)`, binary safe (charset and CRLF aware) |
| `(qe-insert str ...)` | new point; raises `'read-only-buffer` in a read only buffer |
| `(qe-delete-region start end)` | number of deleted bytes; point is adjusted |
| `(qe-replace-string from to [delimited])` | `#t`; replaces from point to the end of the buffer without asking |
| `(qe-search-forward str [bound no-move])` | `(start . end)` or `#f`; point moves to the end of the match unless `no-move` |
| `(qe-re-search-forward pattern [bound flags])` | `(start end (group-start . group-end) ...)` or `#f` |

`flags` accepts the string `"i"` (ignore case), `"m"` (multi line, always
on), `"s"` (dot matches newline) or an integer bitmask; a group that did not
participate is `#f`.

### Buffers and windows

| primitive | returns |
|---|---|
| `(qe-buffer-name)` | buffer name |
| `(qe-buffer-file-name)` | visited file name, or `#f` |
| `(qe-buffer-modified?)` | `#t` when there are unsaved changes |
| `(qe-read-only?)` | `#t` when the buffer is read only |
| `(qe-buffer-list [include-system])` | list of buffer names (system buffers are filtered out) |
| `(qe-switch-buffer name)` | `#t`, or `#f` when there is no such buffer |
| `(qe-get-buffer-create name)` | the buffer name, created if needed; the window is not switched |
| `(qe-kill-buffer [name force])` | `#t`; raises `'buffer-modified` for a modified file buffer without `force` |
| `(qe-find-file path)` | `#t` on success; a relative path is resolved against the process directory |
| `(qe-save-buffer)` | number of bytes written; raises `'no-file-name` |
| `(qe-write-file path)` | number of bytes written, or `#f` |
| `(qe-with-buffer name thunk)` | value of `thunk` |

`qe-with-buffer` runs `thunk` with `name` as the current buffer in a
temporary hidden window and restores the previous buffer, point and window
afterwards, even when `thunk` raises (the error is reported and the form
returns `#f`).  `qe-save-buffer` runs the same `before-save` / `after-save`
hooks as the interactive `M-x save-buffer` command, so Scheme code and
keyboard users see identical behaviour.

### Modes, variables, styles and UI

| primitive | returns |
|---|---|
| `(qe-mode)` | name of the major mode of the current buffer |
| `(qe-set-mode name)` | `#t` on success, `#f` for an unknown mode |
| `(qe-get-var name)` | integer, string or `#f` for an unknown variable |
| `(qe-set-var name value)` | `#t`, or `#f` when the variable is read only or rejects the value |
| `(qe-set-style style property value)` | `#t`; invalid names are reported in `*errors*` |
| `(qe-define-color name value)` | `#t` |
| `(qe-message str)` | `#t`; shows `s7: str` on the status line |
| `(qe-report-error str)` | `#t`; status line and `*errors*` |
| `(qe-redraw)` | `#t` |

### Commands and key bindings

| primitive | returns |
|---|---|
| `(qe-cmd command arg ...)` | unspecified |
| `(qe-define-command name proc [doc] [spec] [keys] [mode])` | symbol |
| `(qe-bind keys command [mode])` | `#t` |
| `(qe-unbind keys [mode])` | `#t` |
| `(qe-key-binding keys [mode])` | command name, or `#f` |

`qe-cmd` runs any built-in command.  Missing arguments take the defaults
declared by the command (`p` repeats once, `q` negates the prefix argument,
`d`/`m`/`z`/`e`/`k` pass point, mark, 0, the buffer size or the last key).
The `*` and `#` spec prefixes are honoured: modifying a read only buffer
raises `'read-only-buffer`, running a `#` command in a popup or minibuffer
raises `'invalid-window`.  A missing or extra mandatory argument raises a
number-of-arguments error and an unknown command raises `'unknown-command`.

`qe-define-command` registers `proc` as the command `name`.  `spec` is an
optional `*`/`#` prefix followed by at most two argument letters:

```text
n  number read from the minibuffer      s  string read from the minibuffer
N  numeric prefix argument, else n      d  point, as a number
p  prefix argument as a number          m  mark, as a number
P  raw prefix argument                  e  buffer size
q  negated prefix argument              z  0
k  last key typed
```

The procedure receives one argument per letter, in order.  `keys` binds the
new command immediately (in `mode` when given), `doc` is the help string.
Redefining a command updates it in place, so existing key bindings keep
working; redefining a name that belongs to a built-in C command raises
`'command-exists`.

`qe-bind` raises `'invalid-key`, `'unknown-command` or `'unknown-mode`
instead of failing silently.  `qe-unbind` can only remove global bindings
and bindings of the current buffer's mode (other modes raise
`'unsupported-mode`), which is what QEmacs exposes.

### Asynchronous helpers

| primitive | returns |
|---|---|
| `(qe-add-timer delay-ms thunk)` | timer id, or `#f` when `thunk` was called immediately |
| `(qe-cancel-timer id)` | `#t` when the timer was still pending |
| `(qe-read-string prompt callback [init] [completion] [history])` | `#t` |
| `(qe-shell-command command)` | `#t` |
| `(qe-yank-text [index])` | text of kill ring entry `index` (default: current), or `#f` |

`qe-read-string` is asynchronous: `callback` is called later with the entered
string, or with `#f` if the input was cancelled.

### Editor hooks

| primitive | returns |
|---|---|
| `(qe-add-hook hook proc [append?])` | `#t` |
| `(qe-remove-hook hook proc)` | `#t` when `proc` was registered |
| `(qe-hooks [hook])` | list of callbacks, or the four lists when called without argument |

The four hooks are `before-save`, `after-save`, `after-mode-change` and
`after-load-file`.  Callbacks take no argument and run with the buffer the
event belongs to as the current buffer.  `qe-add-hook` prepends by default
(like Emacs' `add-hook`); a true `append?` puts the callback after the
existing ones, and registering the same procedure twice is a no-op.  A
callback that raises is reported in `*errors*` and the remaining callbacks
still run, so a broken hook never prevents a save.

### qe-core.scm (L3)

`qe-core.scm` is loaded automatically when s7 initialises (variable
`s7-auto-load-core`, default 1).  It defines nothing that s7 or R5RS already
provides, and it prints nothing.  It uses `define-macro` (Common Lisp style,
unhygienic macros with `gensym`ed temporaries): s7 has no `syntax-rules`.
`qe-core-version` is the library version string; the other `qe-core-*`
helpers belong to the implementation and are not part of the API.

Macros:

```scheme
(save-excursion body ...)
```

Evaluate `body`, then restore the current buffer, point and mark — on normal
completion and when `body` raises (`dynamic-wind`).  Point and mark are byte
offsets captured before `body` runs, so text inserted before them shifts the
restored position; restoring the buffer moves the window back as well
(`qe-switch-buffer` is the only way), and nothing is restored if the buffer
has been killed meanwhile.

```scheme
(with-current-buffer name body ...)
```

`(qe-with-buffer NAME (lambda () body ...))`; `name` may be a string or a
symbol.  The body's value is returned; an error inside the body is reported
and the form returns `#f`.

```scheme
(define-command (name arg ...)
  [doc]
  [#:spec spec] [#:keys keys] [#:mode mode]
  body ...)
```

Defines the procedure `name` and registers it as the command `name`
(`(qe-define-command "name" name doc spec keys mode)`), so the same procedure
can be bound to a key, used as a hook callback or called directly.  The
directives may appear in any order after the optional doc string; each takes
one expression, evaluated when the command is defined.

```scheme
(when-mode mode-name body ...)
```

Registers `body` as an `after-mode-change` callback that only runs when
`(qe-mode)` equals `mode-name` (string or symbol).  The test is inside the
callback because the editor hooks are global.

Configuration DSL: `(global-set-key keys command)`, `(local-set-key keys
command [mode])` (default mode: the current buffer's mode), `(get-var name)`,
`(set-var! name value)`, `(set-style! style property value)`,
`(define-color! name value)`, `(add-hook! hook proc [append?])`,
`(remove-hook! hook proc)`.  They accept symbols where QEmacs wants a string
and pass everything else straight to the primitive.

Short aliases, each one simply the C primitive under a shorter name:

```text
point point-max goto-char mark set-mark! bol eol goto-line line-number
column-number char-after buffer-string insert delete-region replace-string
search-forward re-search-forward buffer-name buffer-file-name
buffer-modified? read-only? buffer-list switch-buffer find-file save-buffer
write-file mode set-mode! redraw message
```

`qe-core.scm` deliberately does not define names such as `load`, `error`,
`read`, `write` or `delete`: those keep their s7 meaning.

### Commands, variables and REPL

| command | purpose |
|---|---|
| `s7-eval` | evaluate an expression from the minibuffer (prefix: insert the value) |
| `s7-load` | load a Scheme file |
| `s7-eval-region` | evaluate the region (prefix: replace it with the value) |
| `s7-eval-buffer` | evaluate the whole buffer (prefix: replace it with the value) |
| `s7-eval-last-sexp` | evaluate the S-expression before point (prefix: insert the value) |
| `scheme-repl` | create or raise the `*scheme*` interaction buffer |

Two variables, both read/write and settable with `M-x set-variable`,
`(set-var! ...)`, or before the first evaluation with
`+eval 'set_variable("s7-eval-timeout-ms", 200)'`:

| variable | meaning |
|---|---|
| `s7-eval-timeout-ms` | wall clock limit of one evaluation in milliseconds, 0 = no limit (default 0) |
| `s7-auto-load-core` | load `qe-core.scm` when s7 is initialised (default 1) |

`s7-eval-timeout-ms` is the reliable way to bound a runaway expression: it is
checked from the begin hook and from every `qe-*` primitive.

The REPL buffer is `*scheme*`, mode `Scheme-REPL`, prompt `s7> `:

| key | command | effect |
|---|---|---|
| `RET` | `s7-repl-send` | evaluate the input area; an incomplete datum continues on a new, indented line |
| `DEL` | `s7-repl-backward-delete` | delete one character of the input, never the prompt |
| `C-a` | `s7-repl-bol` | beginning of the input area |
| `M-p` | `s7-repl-prev-history` | previous history entry (history list `s7-repl`) |
| `M-n` | `s7-repl-next-history` | next history entry |
| `C-c C-l` | `s7-repl-clear` | clear the output, keep the current prompt |
| `C-c C-d` | `s7-repl-doc` | insert the s7 documentation of the symbol at point as comments |

Everything before the input area is read only history.  `RET` with point in
the history copies that line into the input area instead of evaluating it.
Printed values are appended below the prompt (`#<unspecified>` and
`#<undefined>` are suppressed), `display`/`write` output and errors are shown
there too, in the error style.

## Configuration files

Three kinds of Scheme files are read by the bridge:

1. `~/.qe/init.scm` and `--s7-load FILE` / `+load FILE.scm`: unrestricted
   Scheme, evaluated in the normal s7 rootlet.  `(load "foo.scm")` works as
   usual and searches `*load-path*`, which contains the QEmacs resource path.
2. `<dir>/.qerc.scm`: a project configuration file, applied whenever a file
   below `<dir>` is opened.  `qe` walks every parent directory of the opened
   file from the topmost one down (`/a/b/c.txt` tries `/.qerc.scm`,
   `/a/.qerc.scm`, `/a/b/.qerc.scm`) and passes each to the bridge with
   `restricted = 1`.  The file that triggered the load is opened normally
   even when the configuration fails.
3. `qe-core.scm`: the standard library described above.

### Restricted `.qerc.scm`

A restricted file is read datum by datum and evaluated in an environment
containing only the following names (plus keywords and names the file itself
binds with `define`, `lambda`, `let`, `let*`, `letrec`):

```text
define if cond let let* begin lambda quote and or set! else when unless
+ - * / < <= > >= =
eq? equal? not list car cdr cons map filter for-each string-append
string->number number->string length null? pair? list? append reverse
number? string? symbol? list-ref list-tail assoc member memv string-length
substring string=? string->list list->string char=?
qe-get-var qe-set-var qe-set-mode qe-mode qe-bind qe-set-style
qe-define-color qe-message qe-add-hook
```

Anything else is refused before evaluation with an error naming the first
offending symbol, and the loader continues with the next form.  Every file
gets a fresh environment, so definitions do not leak from one project to
another.  `filter` is the one entry of this list that s7 11.9 does not
provide: the static check accepts it, but the form fails at run time with an
unbound variable error.

The restriction is **misuse prevention, not an adversarial sandbox**.  It
stops a typo or a copy/pasted snippet from rewriting the buffer or spawning a
shell, which is what a project configuration file should never do.  It does
not stop a determined attacker (an s7 environment inherits the rootlet, so a
hostile binding can shadow a whitelisted name).  Do not load `.qerc.scm`
files from untrusted sources.

## Known limitations

- **No `syntax-rules`.**  s7 implements Common Lisp style `define-macro`
  (unhygienic, no pattern matching); it also has `define-macro*` and
  `macroexpand`.  Use `gensym` for temporaries, as `qe-core.scm` does.
  `filter`, `keep` and `remove` do not exist in s7 11.9 either.
- **Interruption is cooperative.**  `C-g` is noticed from the s7 begin hook
  and from the entry of every `qe-*` primitive.  s7 only calls the begin hook
  for blocks of three or more expressions (a two expression block is
  compiled to a fast path that skips it), so a loop whose body is a single
  expression — `(let loop () (loop))` — never reaches it and cannot be
  interrupted with `C-g`; such a loop only stops on `s7-eval-timeout-ms` (or
  `SIGINT`).  An interrupted evaluation is not an error: it produces a status
  line message and nothing is added to `*errors*`.
- **Evaluation is single threaded.**  A long running Scheme expression blocks
  the whole editor, including display updates and `C-g` handling of other
  windows.  Use `qe-shell-command` for external work, `qe-add-timer` to
  spread work over the event loop, and `qe-read-string` instead of blocking
  on the minibuffer.
- **No X11.**  `xqe` is not supported; the bridge is developed and tested
  against the TTY front end and headless batch use.
- **`tqe` never contains s7.**  The tiny build loads no plugin and registers
  no Scheme command.
- **Scheme output never goes to the terminal.**  `display`, `write`, error
  messages and stack traces end up in `*messages*`, `*errors*` or `*scheme*`.
  A script that starts `qe` in a pipeline and expects Scheme text on stdout
  must write its result with `(qe-insert ...)` into a buffer and save it.
- `.qerc.scm` files are only read when a file below their directory is
  opened, and there is no cache of failed lookups.
