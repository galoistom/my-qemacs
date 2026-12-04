#!/usr/bin/env python3
"""End-to-end Ido tests using a real PTY, isolated HOME and rendered screen."""

import os
import re
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "s7"))
from test_pty import Failure, QeSession, check  # noqa: E402

MX, RET, TAB, ABORT = b"\x1bx", b"\r", b"\t", b"\x07"
CS, CR, CO, CP = b"\x13", b"\x12", b"\x0f", b"\x10"
FIND, WRITE, SWITCH = b"\x0a\x06", b"\x0a\x17", b"\x0ab"
FILES = ("qemacs.c", "query.py", "quickstart.txt", "Alpha.txt", "Éclair.txt")


@contextmanager
def editor(*, settings="", files=FILES, dirs=()):
    with tempfile.TemporaryDirectory(prefix="qe-ido-") as tmp:
        home, work = Path(tmp) / "home", Path(tmp) / "work"
        home.mkdir()
        work.mkdir()
        for name in files:
            path = work / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"{name} fixture\n", encoding="utf-8")
        for name in dirs:
            (work / name).mkdir()
        args = ["-nw", "-q"]
        if settings:
            args += ["+eval", settings]
        s = QeSession(home, args=args, cwd=work)
        try:
            check(s.expect("*scratch*"), "editor did not start")
            yield s, work
            check(s.quit() == 0, "editor did not quit cleanly")
            check(s.stderr_bytes() == b"", "editor wrote to stderr")
        except Failure:
            if "-v" in sys.argv:
                s.screen.dump("failure")
            raise
        finally:
            s.close()


def send(s, keys, wait=0.25):
    s.write(keys)
    s.pump(wait)


def line(s):
    return s.screen.lines()[-1]


def expect_line(s, expected):
    check(line(s) == expected, f"expected {expected!r}, got {line(s)!r}")


def command(s, name):
    send(s, MX)
    check(s.expect("Command:"), "M-x prompt did not open")
    send(s, name + "\r")


def no_popup(s):
    check("Select a " not in s.screen.text(), "unexpected completion popup")


def t01_inline_initial_and_filter():
    with editor() as (s, work):
        send(s, FIND)
        check("{Alpha.txt | qemacs.c | query.py | quickstart.txt | ...}" in line(s),
              "initial candidates missing or not capped")
        send(s, "Q")
        expect_line(s, f"Find file: {work}/Q {{qemacs.c | query.py | quickstart.txt}}")
        no_popup(s)
        send(s, ABORT)


def t02_cycle_both_directions_and_submit():
    with editor() as (s, work):
        send(s, FIND + b"q")
        send(s, CR)
        expect_line(s, f"Find file: {work}/q {{quickstart.txt | qemacs.c | query.py}}")
        send(s, CS)
        expect_line(s, f"Find file: {work}/q {{qemacs.c | query.py | quickstart.txt}}")
        send(s, CS)
        expect_line(s, f"Find file: {work}/q {{query.py | quickstart.txt | qemacs.c}}")
        no_popup(s)
        send(s, RET)
        check(s.expect("query.py fixture"), "RET did not accept the rotated candidate")


def t03_casefold_command_and_file_substrings():
    with editor() as (s, work):
        send(s, MX)
        send(s, "WINDOW-LEFT")
        check("find-window-left" in line(s), "command substring did not match")
        no_popup(s)
        send(s, ABORT)
        send(s, FIND)
        send(s, "LPh")
        expect_line(s, f"Find file: {work}/LPh {{Alpha.txt}}")
        send(s, RET)
        check(s.expect("Alpha.txt fixture"), "RET did not accept the case folded file")


def t04_casefold_unicode_and_unique_input():
    with editor() as (s, work):
        send(s, FIND)
        send(s, "écl")
        expect_line(s, f"Find file: {work}/écl {{Éclair.txt}}")
        send(s, "a")
        expect_line(s, f"Find file: {work}/écla {{Éclair.txt}}")
        send(s, RET)
        check(s.expect("Éclair.txt fixture"), "Unicode candidate did not open")


def t05_popup_searches_in_both_directions():
    for search_key, query, result in ((CS, "QEMACS", "qemacs.c"),
                                      (CR, "QUICKSTART", "quickstart.txt")):
        with editor() as (s, _):
            send(s, FIND + b"q")
            send(s, CO)
            check(s.expect("Select a file: (3 of 3)"), "C-o did not open the popup")
            send(s, search_key)
            check("I-search" in line(s), "popup key did not start text search")
            send(s, query)
            send(s, RET)
            check(s.expect(f"{result} fixture"), "search RET did not accept the match")


def t06_popup_toggle_and_filtered_refresh():
    with editor() as (s, work):
        send(s, FIND)
        send(s, CO)
        check(s.expect("Select a file: (5 of 5)"), "initial popup did not list files")
        send(s, "qu")
        check(s.expect("Select a file: (2 of 2)"), "typing did not refresh the open popup")
        send(s, CO)
        no_popup(s)
        expect_line(s, f"Find file: {work}/qu {{query.py | quickstart.txt}}")
        send(s, ABORT)


def t07_popup_cap():
    with editor() as (s, _):
        send(s, MX)
        no_popup(s)
        send(s, CO)
        m = re.search(r"Select a command: \(200 of (\d+)\)", s.screen.text())
        check(m and int(m[1]) > 200, "manual command popup was not capped at 200")
        send(s, ABORT)


def t08_tab_stays_inline():
    with editor(files=("alpha.txt", "alpine.txt")) as (s, work):
        send(s, FIND + b"al")
        send(s, TAB)
        expect_line(s, f"Find file: {work}/alp {{alpha.txt | alpine.txt}}")
        send(s, TAB)
        no_popup(s)
        send(s, CS)
        send(s, TAB)
        expect_line(s, f"Find file: {work}/alpine.txt {{alpine.txt}}")
        send(s, ABORT)


def t09_edits_discard_selection_and_no_match():
    with editor() as (s, work):
        send(s, FIND + b"q")
        send(s, CS)
        send(s, b"\x01\x0b")  # kill the entire input, including the directory
        expect_line(s, "Find file:  {Alpha.txt | qemacs.c | query.py | quickstart.txt | ...}")
        send(s, "zzz")
        expect_line(s, "Find file: zzz [No match]")
        send(s, b"\x7f")
        expect_line(s, "Find file: zz [No match]")
        no_popup(s)
        send(s, ABORT)


def t10_literal_find_file():
    with editor() as (s, work):
        send(s, FIND + b"qe")
        check("{qemacs.c}" in line(s), "expected an existing candidate")
        send(s, b"\x1b\r")  # M-RET: submit literal name
        check(re.search(r"\bqe\s+\(", s.screen.lines()[-2]), "M-RET did not open literal qe")
        check("qemacs.c fixture" not in s.screen.text(), "M-RET accepted the candidate")


def t11_write_targets_keep_literal():
    with editor() as (s, work):
        for name in ("qe", "q"):
            send(s, WRITE + name.encode())
            check("qemacs.c" in line(s), "expected a file candidate")
            send(s, RET)
            check((work / name).is_file(), "write-file did not use literal input")
        check((work / "qemacs.c").read_text() == "qemacs.c fixture\n",
              "write-file overwrote the candidate")


def t12_flex_opt_in_and_prefix_rank():
    for settings, match in (("", False), ("ido-flex = 1;", True)):
        with editor(settings=settings, files=("qemacs.c", "qca.txt")) as (s, work):
            send(s, FIND + b"QC")
            suffix = "{qca.txt | qemacs.c}" if match else "{qca.txt}"
            expect_line(s, f"Find file: {work}/QC {suffix}")
            send(s, ABORT)


def t13_ido_never_recurses_legacy_tab_can():
    for settings in ("ido-flex = 1;", "ido-mode = 0;"):
        with editor(settings=settings, files=("deep/needle.txt",)) as (s, work):
            send(s, FIND + b"ne")
            send(s, TAB)
            send(s, TAB)
            if "ido-flex" in settings:
                expect_line(s, f"Find file: {work}/ne [No match]")
                no_popup(s)
            else:
                check("needle.txt" in line(s), "legacy fuzzy TAB no longer recurses")
            send(s, ABORT)


def t14_legacy_command_glob_and_tab():
    with editor(settings="ido-mode = 0;") as (s, _):
        send(s, MX)
        send(s, "find-W")
        send(s, TAB)
        expect_line(s, "Command: find-W")
        no_popup(s)
        send(s, b"\x01\x0b*window*")
        send(s, TAB)
        check(s.expect("Select a command:"), "legacy glob TAB no longer opens popup")
        check("(200 of " not in s.screen.text(), "legacy popup was changed")
        send(s, ABORT)


def t15_non_ido_source_unchanged():
    with editor() as (s, _):
        command(s, "set-style")
        check(s.expect("Style:"), "set-style prompt missing")
        send(s, "cs")
        expect_line(s, "Style: cs")
        send(s, TAB)
        expect_line(s, "Style: css")
        no_popup(s)
        send(s, TAB)
        check(s.expect("Select a style-name:"), "legacy style popup missing")
        check("(2 of 2)" not in s.screen.text(), "legacy popup gained an Ido caption")
        send(s, TAB)
        no_popup(s)
        send(s, ABORT)


def t16_mode_and_directory_sources():
    with editor(dirs=("AlphaDir",), files=("Alpha.txt",)) as (s, work):
        command(s, "set-mode")
        send(s, "CALC")
        check("{calc}" in line(s), "mode name did not match")
        no_popup(s)
        send(s, ABORT)
        command(s, "cd")
        send(s, "LPh")
        expect_line(s, f"Change default directory: {work}/LPh {{AlphaDir/}}")
        send(s, RET)
        check(s.expect("AlphaDir"), "case folded directory was not selected")


def t17_history_with_inline_candidates():
    with editor() as (s, _):
        send(s, FIND + b"query\r")
        check(s.expect("query.py fixture"), "test buffer did not open")
        send(s, SWITCH + b"*scratch*\r")
        send(s, SWITCH)
        send(s, CP)
        check(line(s).endswith(" *scratch* {*scratch*}"), "C-p did not recall history")
        no_popup(s)
        send(s, ABORT)


def t18_cancelled_popup_search_does_not_select_write_target():
    with editor() as (s, work):
        send(s, WRITE + b"q")
        send(s, CO)
        send(s, CR)
        check("I-search" in line(s), "reverse popup search did not start")
        send(s, ABORT)
        check(s.expect("Select a file: (3 of 3)"), "cancelled search closed the popup")
        send(s, RET)
        check((work / "q").is_file(), "cancelled search did not preserve literal write target")
        check((work / "quickstart.txt").read_text() == "quickstart.txt fixture\n",
              "cancelled search overwrote the last candidate")


def t19_relative_and_home_directories():
    with editor(files=("subdir/Deep.txt",)) as (s, work):
        (work.parent / "home" / "Home.txt").touch()
        send(s, FIND)
        for directory, candidate in (("subdir/", "Deep.txt"), ("~/", "Home.txt")):
            send(s, b"\x01\x0b")
            send(s, directory)
            check(f"{directory} {{" in line(s) and candidate in line(s),
                  f"completion did not enter {directory!r}: {line(s)!r}")
        send(s, ABORT)


def t20_existing_ignored_filename_wins():
    with editor(files=("report~", "report~.txt")) as (s, _):
        send(s, FIND + b"report~")
        check("{report~.txt}" in line(s), "expected the exact file to be hidden from completion")
        send(s, RET)
        check(s.expect("report~ fixture"), "candidate hijacked an exact existing filename")


def main(argv):
    wanted = [arg for arg in argv if not arg.startswith("-")]
    cases = [(name, fn) for name, fn in globals().items()
             if name.startswith("t") and name[1:3].isdigit() and callable(fn)
             and (not wanted or any(w in name for w in wanted))]
    if not cases:
        print("No matching tests", file=sys.stderr)
        return 2
    failed = 0
    for name, fn in cases:
        print(f"RUN  {name}", flush=True)
        try:
            fn()
        except Failure as exc:
            print(f"FAIL {name}: {exc}", flush=True)
            failed += 1
        else:
            print(f"PASS {name}", flush=True)
    print(f"----\n{len(cases) - failed} passed, {failed} failed")
    return int(bool(failed))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
