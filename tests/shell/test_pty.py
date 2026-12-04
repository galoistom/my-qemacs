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


if __name__ == "__main__":
    main()
