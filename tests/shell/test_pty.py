#!/usr/bin/env python3
"""Verify that exiting an interactive shell closes only its buffer."""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "s7"))
from test_pty import QeSession, check  # noqa: E402


def mx(session, command):
    session.write(b"\x1bx")
    check(session.expect("Command:"), "M-x prompt missing")
    session.write(command + "\r")


def test_without_term():
    for term in (None, ""):
        with TemporaryDirectory(prefix="qe-shell-no-term-") as home:
            session = QeSession(home, args=("-nw", "-q"), term=term)
            try:
                check(session.expect("*scratch*"), "editor did not start without TERM")
                mx(session, "shell")
                check(session.expect("*shell*"), "shell did not open without TERM")
                session.write("printf 'child-term=%s\\n' \"$TERM\"\r")
                check(session.expect("child-term=xterm-256color"), "shell child TERM missing")
                session.write("exit\r")
                check(session.expect_absent("*shell*"), "shell did not close")

                mx(session, "compile")
                check(session.expect("Compile command:"), "compile prompt missing")
                session.write("printf 'compile-term=%s\\n' \"$TERM\"\r")
                check(session.expect("Compilation finished"), "compile did not finish without TERM")
                check(session.expect("compile-term=xterm-256color"), "compile child TERM missing")
                check(session.quit() == 0, "editor did not quit cleanly")
            finally:
                session.close()
    print("PASS shell and compile with TERM unset or empty")


def test_alternate_screen_prefixes():
    with TemporaryDirectory(prefix="qe-shell-prefixes-") as home:
        Path(home, "previous.txt").write_text("Previous buffer contents\n")
        Path(home, "foreground.py").write_text('''
import os, termios, tty
fd = 0
saved = termios.tcgetattr(fd)
tty.setcbreak(fd)
try:
    print("\\033[?1049hFOREGROUND-READY", flush=True)
    while True:
        key = os.read(fd, 1)
        if key == b"a":
            print("RAW-KEY-RECEIVED", flush=True)
except KeyboardInterrupt:
    pass
finally:
    termios.tcsetattr(fd, termios.TCSADRAIN, saved)
    print("\\033[?1049l", end="", flush=True)
print("INTERRUPT-RECEIVED", flush=True)
''')
        session = QeSession(home, args=("-nw", "-q", "previous.txt"))
        try:
            check(session.expect("Previous buffer contents"), "file did not open")
            mx(session, "shell")
            check(session.expect("*shell*"), "shell did not open")
            session.write("python3 foreground.py\r")
            check(session.expect("FOREGROUND-READY"), "alternate-screen child did not start")
            session.write(b"\x1bx")
            check(session.expect("Command:"), "alternate screen ate M-x")
            session.write(b"\x07\x0ab")
            check(session.expect("Switch to buffer:"), "alternate screen ate C-j b")
            session.write("previous.txt\r")
            check(session.expect("Previous buffer contents"), "could not leave the running terminal app")
            mx(session, "switch-to-buffer")
            check(session.expect("Switch to buffer:"), "could not switch back to shell")
            session.write("*shell*\r")
            check(session.expect("FOREGROUND-READY"), "foreground app lost on buffer switch")
            session.write(b"a")
            check(session.expect("RAW-KEY-RECEIVED"), "normal keys did not reach the foreground app")
            session.write(b"\x03")
            session.pump(0.25)
            check("INTERRUPT-RECEIVED" not in session.screen.text(), "one C-c interrupted the app")
            session.write(b"\x03")
            check(session.expect("INTERRUPT-RECEIVED"), "C-c C-c did not send the PTY interrupt")
            check(session.quit() == 0, "editor did not quit cleanly")
        finally:
            session.close()
    print("PASS alternate-screen shell leaves editor prefixes free; C-c C-c interrupts")


def main():
    with TemporaryDirectory(prefix="qe-shell-") as home:
        previous = "previous.txt"
        Path(home, previous).write_text("Previous buffer contents\n")
        session = QeSession(home, args=("-nw", "-q", previous))
        try:
            check(session.expect("Previous buffer contents"), "file did not open")
            # A background job that keeps the PTY open must not delay closing.
            for exit_command in ("exit", "exit 7", "trap '' HUP; sleep 4 & exit"):
                mx(session, "shell")
                check(session.expect("*shell*"), "shell buffer missing")
                session.write("printf 'shell-%s\\n' ready\r")
                check(session.expect("shell-ready"), "shell did not start")
                session.write(exit_command + "\r")
                check(session.expect("Previous buffer contents", timeout=2),
                      "exit did not promptly restore previous buffer")
                check(session.expect_absent("*shell*"), "shell still visible after exit")

            mx(session, "buffer-list")
            check(session.expect("Buffer list"), "buffer list did not open")
            check(session.expect_absent("*shell*"), "exited shell is still in the buffer list")
            session.write(b"\x07")

            mx(session, "compile")
            check(session.expect("Compile command:"), "compile prompt missing")
            session.write("printf 'kept-%s\\n' output\r")
            check(session.expect("Compilation finished"), "compile did not finish")
            check(session.expect("kept-output"), "compilation output was not retained")
            check(session.quit() == 0, "editor did not quit cleanly")
        finally:
            session.close()
    print("PASS shell exit closes its buffer and retains compilation output")
    test_without_term()
    test_alternate_screen_prefixes()


if __name__ == "__main__":
    main()
