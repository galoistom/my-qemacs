#!/usr/bin/env python3
"""End-to-end PTY tests for the QEmacs s7 Scheme bridge.

The headless suite (tests/s7/run.sh) runs ./qe with stdin redirected from
/dev/null, so it cannot exercise the parts of the bridge that only exist in
a real terminal: raw-mode C-g interrupt detection and the *scheme* REPL.

This script therefore drives the *repository* ./qe binary under a real PTY:

  * an isolated temporary HOME containing .qe/s7bridge.so and
    .qe/qe-core.scm (copied from the worktree) is used, so nothing is ever
    written to the real $HOME and no user config can interfere;
  * ./qe is started with -q (no init file) so that nothing logs an error at
    startup, which would pop up the read-only *errors* buffer and steal the
    keyboard focus;
  * the PTY window size is set explicitly (100x40) via TIOCSWINSZ, so the
    assertions do not depend on the terminal of the caller;
  * the byte stream produced by QEmacs is fed into a small VT100 screen
    model, so assertions are made on the *rendered* screen text instead of
    on the raw escape sequence soup.

Tests:
  1. C-g (0x07) interrupts a long running Scheme evaluation in raw mode and
     the editor stays alive, keeps accepting keys and exits cleanly.
  2. The *scheme* REPL: M-x scheme-repl, auto continuation for a multi-line
     expression, evaluation of a value, of (display ...) output, of a raising
     form, history recall with M-p/M-n, prompt protection with DEL, C-c C-l
     and C-c C-d.
  3. st->repl_buf is reset after every evaluation, so output produced later
     by a global M-x s7-eval goes to *messages* and not into the REPL.

Usage:  python3 tests/s7/test_pty.py [-v]
Exit status is 0 when every test passed, 1 otherwise.
"""

import errno
import fcntl
import os
import pty
import select
import signal
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QE = os.path.join(ROOT, "qe")
PLUGIN = os.path.join(ROOT, "plugins", "s7", "s7bridge.so")
CORE = os.path.join(ROOT, "plugins", "s7", "lib", "qe-core.scm")

COLS, ROWS = 100, 40
VERBOSE = False


def log(msg):
    if VERBOSE:
        print(msg, flush=True)


class Failure(Exception):
    pass


def check(cond, msg):
    if not cond:
        raise Failure(msg)


# ---------------------------------------------------------------- screen ---

class Screen:
    """Very small VT100/xterm screen model: enough to render QEmacs.

    Handles CUP/CUU/CUD/CUF/CUB/CHA/VPA, ED/EL, insert/delete line/char,
    SGR (ignored), OSC strings, charset selection, CR/LF/BS/TAB and UTF-8
    text.  Scrolling at the bottom line is modeled by dropping line 0.
    """

    def __init__(self, rows, cols):
        self.rows = rows
        self.cols = cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.row = 0
        self.col = 0
        self.state = "text"
        self.csi = b""
        self.osc = b""
        self.utf8 = b""
        self.saved = (0, 0)

    # -- helpers ----------------------------------------------------
    def _blank_row(self):
        return [" "] * self.cols

    def _put(self, ch):
        if self.col >= self.cols:
            self.col = 0
            self._index()
        if 0 <= self.row < self.rows and 0 <= self.col < self.cols:
            self.grid[self.row][self.col] = ch
        self.col += 1

    def _index(self):
        self.row += 1
        if self.row >= self.rows:
            self.row = self.rows - 1
            self.grid.pop(0)
            self.grid.append(self._blank_row())

    def _csi_params(self):
        params = []
        cur = 0
        seen = False
        for b in self.csi:
            if 48 <= b <= 57:
                cur = cur * 10 + (b - 48)
                seen = True
            elif b == 59:                       # ';'
                params.append(cur if seen else 0)
                cur = 0
                seen = False
        params.append(cur if seen else 0)
        return params

    def _erase(self, row, start, stop):
        if 0 <= row < self.rows:
            for c in range(max(0, start), min(self.cols, stop)):
                self.grid[row][c] = " "

    # -- byte stream -------------------------------------------------
    def feed(self, data):
        for byte in data:
            self._byte(byte)

    def _byte(self, b):
        st = self.state
        ch = chr(b)

        if st == "text":
            if b == 0x1B:
                self.state = "esc"
            elif b == 0x08:
                if self.col > 0:
                    self.col -= 1
            elif b == 0x09:
                self.col = min(self.cols - 1, (self.col // 8 + 1) * 8)
            elif b == 0x0A:
                self._index()
            elif b == 0x0D:
                self.col = 0
            elif b == 0x07:
                pass
            elif b < 0x20:
                pass
            elif b < 0x80:
                self._put(ch)
            else:
                self.utf8 += bytes((b,))
                self._utf8_flush()
        elif st == "esc":
            if b == 0x5B:                       # '['
                self.state = "csi"
                self.csi = b""
            elif b == 0x5D:                     # ']' OSC
                self.state = "osc"
                self.osc = b""
            elif b in (0x28, 0x29, 0x2A, 0x2B):  # '(', ')', '*', '+'
                self.state = "charset"
            elif b == 0x4D:                     # 'M' reverse index
                self.row = max(0, self.row - 1)
                self.state = "text"
            elif b == 0x44:                     # 'D' index
                self._index()
                self.state = "text"
            elif b == 0x45:                     # 'E' next line
                self.col = 0
                self._index()
                self.state = "text"
            elif b == 0x37:                     # '7' save cursor
                self.saved = (self.row, self.col)
                self.state = "text"
            elif b == 0x38:                     # '8' restore cursor
                self.row, self.col = self.saved
                self.state = "text"
            elif b == 0x63:                     # 'c' reset
                self.grid = [self._blank_row() for _ in range(self.rows)]
                self.row = self.col = 0
                self.state = "text"
            else:
                self.state = "text"
        elif st == "charset":
            self.state = "text"
        elif st == "osc":
            if b == 0x07:                       # BEL terminates OSC
                self.state = "text"
            elif b == 0x1B:
                self.state = "osc_esc"
            else:
                self.osc += bytes((b,))
        elif st == "osc_esc":
            self.state = "text"                 # ESC \ (string terminator)
        elif st == "csi":
            if 0x40 <= b <= 0x7E:
                self._dispatch_csi(ch)
                self.state = "text"
            else:
                self.csi += bytes((b,))
                if len(self.csi) > 64:
                    self.state = "text"

    def _utf8_flush(self):
        data = self.utf8
        if not data:
            return
        need = 1
        b0 = data[0]
        if b0 >= 0xF0:
            need = 4
        elif b0 >= 0xE0:
            need = 3
        elif b0 >= 0xC0:
            need = 2
        if len(data) < need:
            if len(data) > 4:
                self.utf8 = b""
            return
        try:
            ch = data[:need].decode("utf-8")
        except UnicodeDecodeError:
            ch = "?"
        self.utf8 = b""
        self._put(ch)

    def _dispatch_csi(self, final):
        params = self._csi_params()
        row = self.row
        col = self.col
        n = params[0] if params[0] else 1

        if final in "Hf":
            row = (params[0] if params[0] else 1) - 1
            col = (params[1] if len(params) > 1 and params[1] else 1) - 1
        elif final == "A":
            row -= n
        elif final == "B":
            row += n
        elif final == "C":
            col += n
        elif final == "D":
            col -= n
        elif final == "G":
            col = n - 1
        elif final == "d":
            row = n - 1
        elif final == "J":
            if params[0] == 2:
                self.grid = [self._blank_row() for _ in range(self.rows)]
            elif params[0] == 0:
                self._erase(self.row, self.col, self.cols)
                for r in range(self.row + 1, self.rows):
                    self._erase(r, 0, self.cols)
            else:
                self._erase(self.row, 0, self.col)
                for r in range(0, self.row):
                    self._erase(r, 0, self.cols)
        elif final == "K":
            if params[0] == 2:
                self._erase(self.row, 0, self.cols)
            elif params[0] == 0:
                self._erase(self.row, self.col, self.cols)
            else:
                self._erase(self.row, 0, self.col)
        elif final == "P":                      # delete chars
            if 0 <= self.row < self.rows:
                line = self.grid[self.row]
                del line[self.col:self.col + n]
                line.extend([" "] * (self.cols - len(line)))
        elif final == "@":                      # insert chars
            if 0 <= self.row < self.rows:
                line = self.grid[self.row]
                for _ in range(n):
                    line.insert(self.col, " ")
                del line[self.cols:]
        elif final == "L":                      # insert lines
            for _ in range(n):
                if 0 <= self.row < self.rows:
                    self.grid.insert(self.row, self._blank_row())
                    self.grid.pop()
        elif final == "M":                      # delete lines
            for _ in range(n):
                if 0 <= self.row < self.rows:
                    self.grid.pop(self.row)
                    self.grid.append(self._blank_row())
        elif final == "X":
            self._erase(self.row, self.col, self.col + n)
        # everything else (SGR 'm', mode set/reset 'h'/'l', scroll region
        # 'r', ...) is irrelevant for text assertions

        self.row = max(0, min(self.rows - 1, row))
        self.col = max(0, min(self.cols - 1, col))

    # -- assertions ---------------------------------------------------
    def lines(self):
        return ["".join(r).rstrip() for r in self.grid]

    def text(self):
        return "\n".join(self.lines())

    def count(self, needle):
        return self.text().count(needle)

    def dump(self, title="screen"):
        print("---- %s (%dx%d) ----" % (title, self.cols, self.rows))
        for i, line in enumerate(self.lines()):
            if line:
                print("%2d| %s" % (i, line))
        print("---- end %s ----" % title)


# --------------------------------------------------------------- session ---

class QeSession:
    def __init__(self, home, args=(), cwd=None, *, term="xterm"):
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ,
                    struct.pack("HHHH", ROWS, COLS, 0, 0))
        env = {
            "HOME": home,
            "LANG": "C.UTF-8",
            "LC_ALL": "C.UTF-8",
            "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
        }
        if term is not None:
            env["TERM"] = term
        self.errpath = os.path.join(home, "qe-stderr.log")
        self.errfile = open(self.errpath, "w+b")
        self.proc = subprocess.Popen([QE] + list(args),
                                     stdin=slave, stdout=slave,
                                     stderr=self.errfile,
                                     env=env, cwd=cwd or home,
                                     start_new_session=True)
        os.close(slave)
        self.screen = Screen(ROWS, COLS)
        self.raw = b""
        self.cpr_done = 0
        self.eof = False

    # -- I/O ---------------------------------------------------------
    def pump(self, timeout):
        """Read for at most TIMEOUT seconds, feeding the screen model."""
        deadline = time.monotonic() + timeout
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return
            try:
                ready, _, _ = select.select([self.master], [], [], left)
            except OSError:
                change = False
                break
            if not ready:
                return
            try:
                data = os.read(self.master, 65536)
            except OSError as exc:
                if exc.errno == errno.EIO:
                    self.eof = True
                    return
                raise
            if not data:
                self.eof = True
                return
            self.raw += data
            self.screen.feed(data)
            # qe probes the terminal once at startup with ESC[6n (to detect
            # UTF-8); a real terminal answers with the cursor position, and
            # without the answer qe would block in fscanf().
            wanted = self.raw.count(b"\x1b[6n")
            while self.cpr_done < wanted:
                self.write(b"\x1b[1;2R")
                self.cpr_done += 1

    def write(self, data):
        if isinstance(data, str):
            data = data.encode()
        try:
            os.write(self.master, data)
        except OSError:
            pass

    def expect(self, needle, timeout=15.0):
        """Wait until NEEDLE shows up on the rendered screen."""
        deadline = time.monotonic() + timeout
        while True:
            if needle in self.screen.text():
                log("  found %r" % needle)
                return True
            if time.monotonic() >= deadline:
                return False
            self.pump(min(0.2, max(0.01, deadline - time.monotonic())))

    def expect_absent(self, needle, timeout=1.0):
        """Give the editor TIME to redraw, then require NEEDLE to be gone."""
        self.pump(timeout)
        return needle not in self.screen.text()

    def alive(self):
        return self.proc.poll() is None

    def stderr_bytes(self):
        self.errfile.flush()
        size = os.path.getsize(self.errpath)
        if size == 0:
            return b""
        with open(self.errpath, "rb") as fp:
            return fp.read()

    # -- lifecycle ---------------------------------------------------
    def quit(self, timeout=15.0):
        """C-x C-c then wait for a clean exit; returns the exit status."""
        self.write(b"\x18\x03")
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                break
            self.pump(0.1)
        if self.proc.poll() is None:
            self.kill()
            raise Failure("QEmacs did not exit after C-x C-c")
        self.pump(0.2)
        return self.proc.returncode

    def kill(self):
        if self.proc.poll() is None:
            try:
                self.proc.kill()
            except OSError:
                pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            pass
        try:
            os.close(self.master)
        except OSError:
            pass

    def close(self):
        self.kill()
        try:
            self.errfile.close()
        except OSError:
            pass


def static_s7():
    """True when s7 is compiled into ./qe (./configure --enable-s7)."""
    try:
        out = subprocess.run(["nm", "-D", QE], capture_output=True,
                             text=True).stdout
    except OSError:
        return False
    return "qe_s7_builtin_marker" in out


def make_home(tmpdir):
    home = os.path.join(tmpdir, "home")
    qedir = os.path.join(home, ".qe")
    os.makedirs(qedir)
    if os.path.exists(PLUGIN) and not static_s7():
        shutil.copy2(PLUGIN, os.path.join(qedir, "s7bridge.so"))
    if os.path.exists(CORE):
        shutil.copy2(CORE, os.path.join(qedir, "qe-core.scm"))
    return home


def start(home):
    session = QeSession(home, args=["-nw", "-q"])
    if not session.expect("*scratch*", timeout=25):
        session.screen.dump("startup")
        session.close()
        raise Failure("QEmacs did not start (no *scratch* mode line)")
    return session


def repl_input(session):
    """Rendered text of the last REPL prompt line (prompt + current input)."""
    lines = [line for line in session.screen.lines() if "s7>" in line]
    return lines[-1] if lines else ""


def mx(session, command, timeout=10.0):
    """Run M-x COMMAND and wait for the next prompt/screen to settle."""
    session.write(b"\x1bx")
    check(session.expect("Command:", timeout=timeout),
          "M-x minibuffer prompt did not appear")
    session.write(command.encode() + b"\r")


# ----------------------------------------------------------------- tests ---

LOOP_EXPR = "(do ((i 0 (+ i 1))) (#f) (begin i i i))"


def interrupt_scenario(home, how):
    """Run an endless Scheme evaluation, interrupt it, and make sure the
    editor survives, stays responsive and still exits cleanly.

    HOW is "sigint" (a real SIGINT, the headless interrupt path, which the
    temporary SIGINT handler installed by qe_s7.c turns into an interrupt)
    or "ctrl-g" (the 0x07 byte typed on the raw mode tty).
    """
    session = start(home)
    try:
        mx(session, "s7-eval")
        check(session.expect("Expression", timeout=10),
              "s7-eval did not prompt for an expression")
        session.write(LOOP_EXPR.encode() + b"\r")
        # let the loop run past the 150ms interrupt grace period
        session.pump(0.8)
        check(session.alive(),
              "QEmacs died while evaluating an endless Scheme loop")
        if how == "sigint":
            session.proc.send_signal(signal.SIGINT)
        else:
            session.write(b"\x07")              # C-g
        stopped = session.expect("interrupted", timeout=6)
        if not stopped:
            # recover so that the rest of the contract is still checked
            session.proc.send_signal(signal.SIGINT)
            session.expect("interrupted", timeout=6)
        check(stopped, how + " did not interrupt the Scheme evaluation")
        check(session.alive(), "QEmacs died after the interrupt")
        # the session must still be responsive: plain typing reaches *scratch*
        session.write(b"Zq9")
        check(session.expect("Zq9", timeout=10),
              "the editor does not react to keys after the interrupt")
        rc = session.quit()
        check(rc == 0, "QEmacs exited with status %r after the interrupt test"
              % (rc,))
        check(session.stderr_bytes() == b"",
              "QEmacs wrote to stderr: %r" % session.stderr_bytes()[:400])
    finally:
        if session.alive():
            session.kill()
        session.close()


def test_sigint_interrupt(home):
    """SIGINT must break a running Scheme evaluation (headless path)."""
    interrupt_scenario(home, "sigint")


def test_ctrl_g_interrupt(home):
    """A raw-mode C-g (0x07) must break a running Scheme evaluation."""
    try:
        interrupt_scenario(home, "ctrl-g")
    except Failure as exc:
        raise Failure(
            "%s -- NOTE: qe_s7.c:s7_tty_take_key() only reads the pending key "
            "when screen->dpy.name is \"tty\", but the tty display driver is "
            "registered as \"vt100\" (tty.c: QEDisplay tty_dpy), so the raw "
            "mode C-g byte is never looked at.  The timeout and SIGINT "
            "interrupt paths do work.  Suggested one line fix (qe_s7.c, not "
            "owned by the REPL worktree): accept \"vt100\" as well, e.g. "
            "strcmp(screen->dpy.name, \"tty\") == 0 || strcmp(screen->dpy.name, "
            "\"vt100\") == 0." % (exc,))


def test_repl(home):
    """The *scheme* REPL: continuation, evaluation, errors and history."""
    session = start(home)
    try:
        mx(session, "scheme-repl")
        check(session.expect("s7>", timeout=15),
              "M-x scheme-repl did not open the *scheme* buffer")

        # 1. multi-line input: RET must continue instead of evaluating
        session.write(b"(define (sq x)\r")
        check(session.expect("(define (sq x)", timeout=10),
              "the first input line was not echoed in the REPL")
        session.write(b"(* x x))\r")
        check(session.expect("(* x x))", timeout=10),
              "the continuation line was not echoed")
        check(session.expect("sq", timeout=10)
              and any(l.strip() == "sq" for l in session.screen.lines()),
              "the define result was not printed on its own line")
        # the second line must be indented by the auto continuation
        indented = [l for l in session.screen.lines() if "(* x x))" in l]
        check(any(l.startswith("  ") for l in indented),
              "the auto continuation did not indent the second line: %r"
              % (indented,))

        # 2. a plain value
        session.write(b"(sq 9)\r")
        check(session.expect("81", timeout=10),
              "the REPL did not print the value 81")

        # 3. captured stdout
        session.write(b'(display "hello\\n")\r')
        check(session.expect("hello", timeout=10),
              "captured (display ...) output was not shown in the REPL")

        # 4. an error must be reported, styled as an error, and the REPL
        #    must survive it
        session.write(b"(car 5)\r")
        check(session.expect("car", timeout=10),
              "the error message for (car 5) is missing")
        error_lines = [l for l in session.screen.lines()
                       if "car" in l and "s7:" in l]
        check(error_lines, "no error line containing 's7:' for (car 5)")
        check(session.alive(), "the session died on a Scheme error")

        # 5. M-p recalls the previous input, M-n clears it again
        before = session.screen.count("(car 5)")
        session.write(b"\x1bp")                 # M-p
        session.pump(0.3)
        after = session.screen.count("(car 5)")
        check(after > before,
              "M-p did not restore the last history entry (%d -> %d)"
              % (before, after))
        session.write(b"\x1bn")                 # M-n
        session.pump(0.3)
        check(session.screen.count("(car 5)") == before,
              "M-n did not clear the recalled history entry")

        # 6. the prompt is protected: DEL at the start of the input area is
        #    a no-op, and typing keeps working
        session.write(b"(* 11")                  # partial input
        session.pump(0.3)
        session.write(b"\x7f\x7f")               # DEL x2 -> normal editing
        session.pump(0.3)
        check(repl_input(session).endswith("(*"),
              "DEL does not delete inside the input area any more: %r"
              % (repl_input(session),))
        prompts_before = session.screen.count("s7>")
        session.write(b"\x01")                   # C-a -> start of the input
        session.write(b"\x7f\x7f\x7f")          # DEL x3 -> refused
        session.pump(0.4)
        check(session.screen.count("s7>") == prompts_before,
              "DEL removed the REPL prompt(s)")
        check(repl_input(session).endswith("(*"),
              "DEL deleted text before the input area: %r"
              % (repl_input(session),))
        session.write(b"\x05")                   # C-e -> end of the input
        session.write(b"11 11)\r")               # (* 11 11) -> 121
        check(session.expect("121", timeout=10),
              "the REPL stopped working after DEL on the prompt")

        # 7. C-c C-d inserts the documentation of the symbol at point as a
        #    comment block above the prompt line
        session.write(b"(vector-length")
        session.write(b"\x03\x04")              # C-c C-d
        check(session.expect(";;", timeout=10),
              "C-c C-d did not insert a documentation comment")
        doc_lines = [l for l in session.screen.lines() if l.startswith(";;")]
        check(any("vector-length" in l for l in doc_lines),
              "the documentation block does not mention vector-length: %r"
              % (doc_lines,))
        check(any(l.startswith("s7> (vector-length")
                  for l in session.screen.lines()),
              "C-c C-d damaged the prompt line")
        check(session.alive(), "the session died on C-c C-d")
        # drop the unfinished input again (M-n at the end of the history)
        session.write(b"\x1bn")
        session.pump(0.3)

        # 8. C-c C-l clears the output but keeps a usable prompt
        session.write(b"\x03\x0c")
        check(session.expect_absent("81", timeout=2.0),
              "C-c C-l did not clear the REPL output")
        check(session.expect("s7>", timeout=5),
              "C-c C-l removed the prompt")
        session.write(b"(* 6 7)\r")
        check(session.expect("42", timeout=10),
              "the REPL does not work after C-c C-l")

        rc = session.quit()
        check(rc == 0, "QEmacs exited with status %r after the REPL test"
              % (rc,))
        check(session.stderr_bytes() == b"",
              "QEmacs wrote to stderr: %r" % session.stderr_bytes()[:400])
    finally:
        if session.alive():
            session.kill()
        session.close()


def test_output_after_repl_eval(home):
    """st->repl_buf must be reset: later output goes to *messages*."""
    session = start(home)
    try:
        mx(session, "scheme-repl")
        check(session.expect("s7>", timeout=15),
              "M-x scheme-repl did not open the *scheme* buffer")
        session.write(b'(display "inrepl\\n")\r')
        check(session.expect("inrepl", timeout=10),
              "the REPL did not receive (display ...) output")

        # a global evaluation from the REPL window: its output must NOT be
        # appended to the REPL buffer, it belongs to *messages*
        mx(session, "s7-eval")
        check(session.expect("Expression", timeout=10),
              "s7-eval did not prompt for an expression")
        session.write(b'(display "globalmarker")\r')
        session.pump(1.0)
        check(session.alive(), "the session died on the global s7-eval")
        # the only place the marker may appear is the status line (the
        # result of s7-eval itself); the *scheme* buffer must not grow a
        # new output line, which is what would happen if st->repl_buf had
        # not been reset to NULL after the previous REPL evaluation
        lines = session.screen.lines()
        check(not any(l.strip() == "globalmarker" for l in lines),
              "output of a global s7-eval leaked into the *scheme* buffer "
              "(st->repl_buf was not reset): %r"
              % ([l for l in lines if "globalmarker" in l],))

        # ... and it really landed in *messages*
        mx(session, "switch-to-buffer")
        check(session.expect("Switch to buffer", timeout=10),
              "switch-to-buffer did not prompt for a buffer name")
        session.write(b"*messages*\r")
        session.pump(1.0)
        check(session.expect("globalmarker", timeout=10),
              "the output of the global s7-eval is missing from *messages*")

        rc = session.quit()
        check(rc == 0, "QEmacs exited with status %r after the output test"
              % (rc,))
        check(session.stderr_bytes() == b"",
              "QEmacs wrote to stderr: %r" % session.stderr_bytes()[:400])
    finally:
        if session.alive():
            session.kill()
        session.close()


def test_shell_no_crash(home):
    """M-x shell must not crash the editor.

    The colorizer looked the tree-sitter state up with the *window* mode
    instead of the colorized mode, so the shell mode's buffer mode data was
    cast to TSBufferState and a garbage parser pointer reached
    ts_parser_parse().  Reproduce with a tree-sitter buffer in front."""
    session = QeSession(home, args=["-nw", "-q", "treesitter.c"])
    if not session.expect("treesitter.c", timeout=25):
        session.screen.dump("shell-startup")
        session.close()
        raise Failure("QEmacs did not open treesitter.c")
    try:
        mx(session, "shell")
        session.pump(2.0)
        check(session.alive(),
              "QEmacs died on M-x shell (tree-sitter mode data mixup)")
        # the shell buffer is now displayed: force a redraw and stay alive
        session.write(b"\x0c")          # C-l
        session.pump(1.0)
        check(session.alive(), "QEmacs died while redrawing the shell buffer")
        check("shell" in session.screen.text().lower(),
              "the shell buffer is not displayed")
        check(session.stderr_bytes() == b"",
              "QEmacs wrote to stderr: %r" % session.stderr_bytes()[:400])
    finally:
        if session.alive():
            session.kill()
        session.close()


def test_eval_buffer(home):
    cases = [
        ("eval-test.scm", ";;; } belongs to a Scheme comment\n(+ 123400 167)\n", "123567"),
        ("eval-bad.qe", "}\n", "unexpected token in QEScript statement"),
        ("eval-block.qe", "{\n", "missing '}'"),
        ("eval-malformed.qe", "(123567\n", "')' expected"),
        ("eval-skipped.qe", "if (0) 123abc; 456789\n", "invalid number"),
    ]
    for name, code, expected in cases:
        with open(os.path.join(home, name), "w", encoding="utf-8") as fp:
            fp.write(code)
        session = QeSession(home, args=("-nw", "-q", name))
        try:
            check(session.expect(name), "test buffer did not open")
            if name == "eval-malformed.qe":
                session.write(b"\x15")  # C-u: would replace the source on success
            mx(session, "eval-buffer")
            check(session.expect(expected, timeout=3),
                  "eval-buffer did not report %r for %s" % (expected, name))
            if name == "eval-malformed.qe":
                check("(123567" in session.screen.lines()[0], "failed evaluation erased the source")
            if name == "eval-skipped.qe":
                check("456789" not in session.screen.lines()[-1], "evaluation continued after a syntax error")
            check(session.quit() == 0, "editor locked up after evaluating %s" % name)
        finally:
            session.close()


TESTS = [
    ("eval-buffer dialect and parser progress", test_eval_buffer),
    ("M-x shell (no crash)", test_shell_no_crash),
    ("sigint interrupt", test_sigint_interrupt),
    ("ctrl-g interrupt (raw tty)", test_ctrl_g_interrupt),
    ("scheme REPL", test_repl),
    ("repl_buf reset / *messages*", test_output_after_repl_eval),
]


def main(argv):
    global VERBOSE
    VERBOSE = "-v" in argv or "--verbose" in argv

    wanted = [QE] if static_s7() else [QE, PLUGIN]
    missing = [p for p in wanted if not os.path.exists(p)]
    if missing:
        print("test_pty.py: missing %s (run 'make qe && make s7-plugin')"
              % ", ".join(missing), file=sys.stderr)
        return 2

    tmp = tempfile.mkdtemp(prefix="qe-s7-pty.")
    home = make_home(tmp)
    failed = []
    try:
        for name, func in TESTS:
            print("RUN  %s" % name, flush=True)
            try:
                func(home)
                print("PASS %s" % name, flush=True)
            except Failure as exc:
                print("FAIL %s: %s" % (name, exc), flush=True)
                failed.append(name)
            except Exception as exc:              # noqa: BLE001 - report all
                print("FAIL %s: unexpected %s: %s"
                      % (name, type(exc).__name__, exc), flush=True)
                failed.append(name)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    if failed:
        print("----")
        print("%d passed, %d failed: %s"
              % (len(TESTS) - len(failed), len(failed), ", ".join(failed)),
              file=sys.stderr)
        return 1
    print("----")
    print("%d passed, 0 failed" % len(TESTS))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
