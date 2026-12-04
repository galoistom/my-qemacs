#!/usr/bin/env python3
"""End-to-end PTY tests for the ido style minibuffer completion.

The tests drive the *repository* ./qe binary under a real PTY (the same
approach and screen model as tests/s7/test_pty.py, which is imported) and
assert on the rendered screen:

  * the completion popup of the CF_IDO sources is capped at
    IDO_MAX_CANDIDATES entries and its caption shows the number of matches
    (the other sources still list everything);
  * for the sources flagged CF_IDO (command, mode, buffer, file, dir)
    typing filters the popup incrementally, never inserts the longest
    common prefix, completes unique matches, keeps the input when nothing
    matches and lets C-n/C-p select a candidate with an inline preview;
  * C-s/C-r cycle through the candidates in either direction, and C-o
    opens the popup without inserting a completion;
  * TAB keeps the legacy "insert longest prefix / second TAB closes the
    popup" semantics;
  * the 21 other completion sources and `ido-mode = 0` are unchanged;
  * flex (subsequence) matching is off by default, opt-in with
    `ido-flex = 1`, applies to typing and the manual popup, and never
    recurses into subdirectories.

Each test gets a fresh temporary HOME (nothing is written to the real
$HOME) and a fresh `work` directory used as the editor's current
directory, so the file completion fixtures are deterministic.

Usage:  python3 tests/ido/test_pty_ido.py [-v] [name-filter]
Exit status is 0 when every test passed, 1 otherwise.
"""

import os
import re
import shutil
import sys
import tempfile
import time
import traceback

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QE = os.path.join(ROOT, "qe")

# reuse the PTY session and VT100 screen model from the s7 test suite
sys.path.insert(0, os.path.join(ROOT, "tests", "s7"))
from test_pty import Failure, QeSession, check, make_home, log  # noqa: E402

ROWS, COLS = 40, 100
VERBOSE = "-v" in sys.argv or "--verbose" in sys.argv

# key sequences (this build binds the C-x like prefix to C-j)
MX = b"\x1bx"            # M-x
RET = b"\r"
TAB = b"\t"
CN = b"\x0e"             # C-n
CP = b"\x10"             # C-p
CS = b"\x13"             # C-s
CR = b"\x12"             # C-r
CO = b"\x0f"             # C-o
DEL = b"\x7f"
FIND_FILE = b"\x0a\x06"  # C-j C-f
SWITCH_BUFFER = b"\x0a\x62"  # C-j b

FIXTURES = ("qemacs.c", "quickstart.txt", "query.py")


# ---------------------------------------------------------------- helpers ---

def mode_line(sess):
    """Rendered mode line (the line just above the echo area)."""
    return sess.screen.lines()[-2]


def echo_line(sess):
    """Rendered minibuffer / echo area: the last line of the screen."""
    return sess.screen.lines()[-1]


def screen_text(sess):
    return sess.screen.text()


def typ(sess, text, wait=0.4):
    """Type TEXT (str or bytes) and let the editor redraw."""
    sess.write(text.encode() if isinstance(text, str) else text)
    sess.pump(wait)


def mx(sess, command, wait=0.5):
    """M-x COMMAND RET, waiting for the prompt and for the command to run."""
    sess.write(MX)
    check(sess.expect("Command:", timeout=10), "M-x prompt did not appear")
    typ(sess, command, wait)
    sess.write(RET)
    sess.pump(wait)


def make_work(tmp, files=FIXTURES, dirs=()):
    """Create the test fixtures in TMP/work and return that directory."""
    work = os.path.join(tmp, "work")
    os.makedirs(work, exist_ok=True)
    for name in files:
        with open(os.path.join(work, name), "w") as fp:
            fp.write("/* %s fixture */\n" % name)
    for name in dirs:
        os.makedirs(os.path.join(work, name), exist_ok=True)
    return work


def start(home, work, extra=(), args=None, files=(), expect="*scratch*"):
    """Start ./qe in WORK with an isolated HOME and wait for EXPECT."""
    argv = list(args or ["-nw", "-q"]) + list(extra) + list(files)
    session = QeSession(home, args=argv, cwd=work)
    if not session.expect(expect, timeout=25):
        session.screen.dump("startup")
        session.close()
        raise Failure("QEmacs did not start (no %r on screen)" % (expect,))
    return session


def finish(session, label):
    """Check a clean exit and an empty stderr stream."""
    rc = session.quit()
    check(rc == 0, "%s: QEmacs exited with status %r" % (label, rc))
    check(session.stderr_bytes() == b"",
          "%s: QEmacs wrote to stderr: %r"
          % (label, session.stderr_bytes()[:400]))


def run_test_body(func, tmp, label):
    """Run FUNC(tmp) with its own HOME and work directory."""
    home = make_home(tmp)
    work = make_work(tmp)
    try:
        func(home, work)
    except Failure:
        if VERBOSE:
            traceback.print_exc()
        raise
    log("%s done" % label)


# ------------------------------------------------------------------ tests ---

def t01_mx_popup_cap_and_caption(home, work):
    """The M-x popup lists at most IDO_MAX_CANDIDATES (200) entries and
    its caption shows "(shown of total)"."""
    session = start(home, work)
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, TAB, 1.5)
        check(session.expect("Select a command: (200 of ", timeout=10),
              "the completion popup caption does not show '200 of <total>': %r"
              % ([l for l in session.screen.lines() if "Select a" in l],))
        m = re.search(r"Select a command: \((\d+) of (\d+)\)",
                      screen_text(session))
        check(m is not None and int(m.group(1)) == 200
              and int(m.group(2)) > 200,
              "the popup is not capped at 200 entries: %r"
              % (m.group(0) if m else None,))
        text = screen_text(session)
        check("TeX-command-master" in text,
              "the popup does not list its first command")
        check(echo_line(session) == "Command:",
              "TAB with an empty input changed the minibuffer: %r"
              % (echo_line(session),))
        # a TAB (legacy path) does not auto-submit anything
        check(session.alive(), "the editor died on the capped popup")
        typ(session, b"\x07")            # C-g: abort the minibuffer
        finish(session, "t01")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t02_mx_keeps_input_no_lcp(home, work):
    """Typing in M-x filters the popup but never inserts the longest
    common prefix."""
    session = start(home, work)
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "fi", 1.0)
        check(echo_line(session) == "Command: fi",
              "the typed input was modified: %r" % (echo_line(session),))
        check("Select a command:" in screen_text(session),
              "the popup did not appear while typing")
        text = screen_text(session)
        check("filelist-tab" in text,
              "the popup is not filtered to the 'fi' commands")
        check("about-qemacs" not in text,
              "the popup is not filtered: unrelated commands are listed")
        m = re.search(r"Select a command: \((\d+) of (\d+)\)", text)
        check(m is not None,
              "the popup caption does not show the number of matches")
        check(m.group(1) == m.group(2) and int(m.group(2)) > 1,
              "the popup caption is wrong: %r" % (m.group(0),))
        typ(session, b"\x07")
        finish(session, "t02")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t03_mx_unique_autocomplete(home, work):
    """A unique match is inserted without pressing TAB."""
    session = start(home, work)
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "find-window-u", 1.2)
        check(echo_line(session) == "Command: find-window-up",
              "the unique match was not completed: %r"
              % (echo_line(session),))
        check("Select a command:" not in screen_text(session),
              "the popup was left open after a unique completion")
        typ(session, b"\x07")
        finish(session, "t03")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t04_mx_no_match_keeps_text(home, work):
    """No match: the popup is closed and the input is kept."""
    session = start(home, work)
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        # 'fi' has many matches, 'fiz' has none: no unique completion can
        # have happened before the input stops matching
        typ(session, "fizz", 1.0)
        check(echo_line(session) == "Command: fizz",
              "the input was modified when nothing matches: %r"
              % (echo_line(session),))
        check("Select a command:" not in screen_text(session),
              "the popup was left open with no match")
        check("no match" not in screen_text(session).lower()
              and "error" not in screen_text(session).lower(),
              "an error popup was raised for a non matching input: %r"
              % (echo_line(session),))
        check(session.alive(), "the editor died on a non matching input")
        typ(session, b"\x07")
        finish(session, "t04")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t05_tab_lcp_unchanged(home, work):
    """TAB keeps the legacy semantics: insert the longest common prefix,
    a second TAB closes the popup."""
    session = start(home, work)
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "find-window", 1.0)
        check(echo_line(session) == "Command: find-window",
              "typing inserted the longest common prefix: %r"
              % (echo_line(session),))
        typ(session, TAB, 1.0)
        check(echo_line(session) == "Command: find-window-",
              "TAB did not insert the longest common prefix: %r"
              % (echo_line(session),))
        check("Select a command:" in screen_text(session),
              "TAB did not open the popup")
        typ(session, TAB, 1.0)
        typ(session, TAB, 1.0)
        check("Select a command:" not in screen_text(session),
              "a repeated TAB did not close the popup")
        typ(session, b"\x07")
        finish(session, "t05")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t06_cn_preview_and_ret(home, work):
    """C-n/C-p move in the popup and preview the candidate inline in the
    minibuffer; RET commits the previewed candidate."""
    session = start(home, work)
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "q", 1.2)
        check("Select a file:" in screen_text(session),
              "no file popup appeared while typing")
        check(echo_line(session) == "Find file: %s/q" % work,
              "the typed input was modified: %r" % (echo_line(session),))
        typ(session, CN, 0.6)
        check(echo_line(session) == "Find file: %s/query.py" % work,
              "C-n did not preview the next candidate: %r"
              % (echo_line(session),))
        typ(session, CP, 0.6)
        check(echo_line(session) == "Find file: %s/qemacs.c" % work,
              "C-p did not preview the previous candidate: %r"
              % (echo_line(session),))
        session.write(RET)
        session.pump(1.5)
        check("qemacs.c fixture" in screen_text(session),
              "RET did not open the previewed file: %r"
              % (session.screen.lines()[0],))
        finish(session, "t06")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t07_cxb_history_vs_select(home, work):
    """With no matches C-p recalls the history, with matches shown C-p
    selects a completion candidate instead."""
    session = start(home, work, files=("qemacs.c", "query.py"),
                    expect="query.py fixture")
    try:
        def switch(direction):
            """Switch to the candidate selected with C-N/C-P in the popup."""
            session.write(SWITCH_BUFFER)
            check(session.expect("Switch to buffer:", timeout=10),
                  "switch-to-buffer prompt missing")
            typ(session, "q", 1.2)
            check("Select a buffer:" in screen_text(session),
                  "no buffer popup appeared while typing")
            typ(session, direction, 0.8)
            session.write(RET)
            session.pump(1.2)

        # (a) build a two entry history: qemacs.c then query.py
        switch(CP)                        # qemacs.c
        check("qemacs.c fixture" in screen_text(session),
              "the first switch did not display qemacs.c: %r"
              % (session.screen.lines()[0],))
        switch(CN)                        # query.py
        check("query.py fixture" in screen_text(session),
              "the second switch did not display query.py: %r"
              % (session.screen.lines()[0],))

        # (b) empty input: no popup, C-p is a pure history recall
        session.write(SWITCH_BUFFER)
        check(session.expect("Switch to buffer:", timeout=10),
              "switch-to-buffer prompt missing")
        check("Select a buffer:" not in screen_text(session),
              "a buffer popup was opened before any input was typed")
        typ(session, CP, 0.6)
        typ(session, CP, 0.6)
        check("Select a buffer:" not in screen_text(session),
              "a buffer popup was opened for an empty input")
        session.write(RET)
        session.pump(1.2)
        check("qemacs.c fixture" in screen_text(session),
              "the history recall did not switch to the older entry: %r"
              % (session.screen.lines()[0],))

        # (c) with matches shown C-n selects a candidate (no history)
        session.write(SWITCH_BUFFER)
        check(session.expect("Switch to buffer:", timeout=10),
              "switch-to-buffer prompt missing")
        typ(session, "q", 1.2)
        check("Select a buffer:" in screen_text(session),
              "no buffer popup appeared while typing")
        typ(session, CN, 0.8)
        check("Select a buffer:" in screen_text(session),
              "selecting a candidate closed the popup")
        session.write(RET)
        session.pump(1.5)
        check("query.py fixture" in screen_text(session),
              "RET did not switch to the selected buffer: %r"
              % (session.screen.lines()[0],))
        finish(session, "t07")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t08_find_file_new_name_no_commit(home, work):
    """A popup that was never explicitly selected from must not replace
    the typed file name: new file names keep working."""
    session = start(home, work)
    try:
        # (a) matching files are listed but the input is not replaced
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "q", 1.2)
        check("Select a file:" in screen_text(session),
              "no file popup appeared while typing")
        session.write(RET)
        session.pump(1.5)
        check("(New file)" in echo_line(session),
              "RET without selection did not open the typed name: %r"
              % (echo_line(session),))
        check("qemacs.c" not in mode_line(session),
              "RET committed a popup entry that was never selected: %r"
              % (mode_line(session),))

        # (b) a name that matches nothing works as before
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "brand-new.txt", 1.5)
        check(echo_line(session) == "Find file: %s/brand-new.txt" % work,
              "the typed name was altered: %r" % (echo_line(session),))
        session.write(RET)
        session.pump(1.5)
        check("brand-new.txt" in mode_line(session),
              "the new file buffer was not opened: %r" % (mode_line(session),))

        # (c) typing a name that transiently matches a single file: the
        # automatic completion is only previewed, so the typed name is
        # never mangled by it
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "qemacs.c", 1.5)
        check(echo_line(session) == "Find file: %s/qemacs.c" % work,
              "typing past a unique match was mangled: %r"
              % (echo_line(session),))
        session.write(RET)
        session.pump(1.5)
        check("qemacs.c fixture" in screen_text(session),
              "RET did not open the typed file: %r"
              % (session.screen.lines()[0],))
        finish(session, "t08")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t09_non_ido_sources_unchanged(home, work):
    """A completion source without CF_IDO (style-name) keeps the legacy
    behaviour: no popup while typing, longest prefix on TAB, and the
    popup caption is left untouched."""
    session = start(home, work)
    try:
        mx(session, "set-style", 1.0)
        check(session.expect("Style:", timeout=10),
              "set-style did not prompt for a style name")
        typ(session, "cs", 1.0)
        check("Select a style-name:" not in screen_text(session),
              "a popup was opened for a non ido completion source")
        check(echo_line(session) == "Style: cs",
              "the typed input was modified: %r" % (echo_line(session),))
        typ(session, TAB, 1.0)
        check(echo_line(session) == "Style: css",
              "TAB did not insert the longest common prefix: %r"
              % (echo_line(session),))
        check("Select a style-name:" not in screen_text(session),
              "the popup was opened before the prefix was completed")
        typ(session, TAB, 1.0)
        check("Select a style-name:" in screen_text(session),
              "TAB did not open the popup of a legacy completion source: %r"
              % (session.screen.lines()[5],))
        check("css" in screen_text(session)
              and "css-default" in screen_text(session),
              "the legacy popup does not list the matching style names")
        check("(2 of 2)" not in screen_text(session),
              "the ido caption was applied to a non ido completion source")
        typ(session, TAB, 1.0)
        check("Select a style-name:" not in screen_text(session),
              "the repeated TAB did not close the popup")
        typ(session, b"\x07\x07")        # close + abort the minibuffer
        session.pump(0.5)
        finish(session, "t09")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t10_ido_off_is_legacy(home, work):
    """ido-mode = 0 restores the legacy behaviour."""
    session = start(home, work, extra=("+eval", "ido-mode = 0;"))
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "find-window", 1.0)
        check("Select a command:" not in screen_text(session),
              "the popup was opened while typing with ido-mode = 0")
        check(echo_line(session) == "Command: find-window",
              "the input was modified with ido-mode = 0: %r"
              % (echo_line(session),))
        typ(session, TAB, 1.2)
        check(echo_line(session) == "Command: find-window-",
              "TAB did not insert the longest common prefix: %r"
              % (echo_line(session),))
        typ(session, TAB, 1.2)
        check("Select a command:" in screen_text(session),
              "TAB did not open the popup with ido-mode = 0")
        typ(session, b"\x07\x07")
        session.pump(0.5)
        finish(session, "t10")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t11_flex_subsequence(home, work):
    """ido-flex = 1 allows subsequence matching, ido-flex = 0 does not."""
    # (a) default: no flex matching
    session = start(home, work)
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "qc", 1.2)
        check("Select a file:" not in screen_text(session),
              "a flex match was used with ido-flex = 0")
        check(echo_line(session) == "Find file: %s/qc" % work,
              "the typed input was modified: %r" % (echo_line(session),))
        typ(session, b"\x07")
        finish(session, "t11a")
    finally:
        if session.alive():
            session.kill()
        session.close()

    # (b) flex enabled: "qc" matches *q*c*
    session = start(home, work, extra=("+eval", "ido-flex = 1;"))
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "qc", 1.5)
        text = screen_text(session)
        check("Select a file: (2 of 2)" in text,
              "the flex match count is wrong: %r"
              % ([l for l in session.screen.lines() if "Select a" in l],))
        check("qemacs.c" in text, "qemacs.c does not match *q*c*")
        check("quickstart.txt" in text,
              "quickstart.txt does not match *q*c*")
        check("query.py" not in text, "query.py wrongly matches *q*c*")
        check("zoo.md" not in text, "zoo.md wrongly matches *q*c*")
        check(echo_line(session) == "Find file: %s/qc" % work,
              "the typed input was modified: %r" % (echo_line(session),))
        typ(session, b"\x07")
        finish(session, "t11b")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t12_flex_typing_no_recursion(home, work):
    """The flex typing path never recurses into subdirectories (the legacy
    TAB fuzzy path still does), so typing is bounded and fast."""
    deep = os.path.join(work, "deep")
    os.makedirs(deep, exist_ok=True)
    with open(os.path.join(deep, "needle.txt"), "w") as fp:
        fp.write("needle\n")
    # make a recursive scan clearly more expensive than a single readdir
    for i in range(1500):
        path = os.path.join(deep, "filler%04d.dat" % i)
        if not os.path.exists(path):
            with open(path, "w"):
                pass

    # (a) flex: the typing path must not recurse, TAB keeps the legacy
    #     recursion semantics
    session = start(home, work, extra=("+eval", "ido-flex = 1;"))
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        t0 = time.monotonic()
        typ(session, "ne", 0.3)
        session.expect("Find file:", timeout=5)
        elapsed = time.monotonic() - t0
        check("needle" not in screen_text(session),
              "the flex typing path recursed into deep/ and found needle.txt")
        check(echo_line(session) == "Find file: %s/ne" % work,
              "typing changed the input in flex mode: %r"
              % (echo_line(session),))
        check(elapsed < 1.5,
              "flex typing took %.2fs (directory recursion?)" % elapsed)
        check(session.alive(), "the editor died in flex mode")
        # the first TAB is the legacy (non recursive) stage, the second one
        # uses the legacy fuzzy recursion: flex does not change TAB
        typ(session, TAB, 0.5)
        check("needle" not in screen_text(session),
              "the first TAB recursed in flex mode")
        typ(session, TAB, 1.5)
        check("needle.txt" in echo_line(session),
              "TAB no longer uses the legacy fuzzy recursion in flex mode: %r"
              % (echo_line(session),))
        typ(session, b"\x07")
        finish(session, "t12a")
    finally:
        if session.alive():
            session.kill()
        session.close()

    # (b) legacy fuzzy (flex off) does recurse: the second TAB finds the
    #     nested file and completes it
    session = start(home, work)
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "ne", 0.8)
        typ(session, TAB, 0.5)
        typ(session, TAB, 1.5)
        check("needle.txt" in echo_line(session),
              "the legacy fuzzy recursion no longer finds nested files: %r"
              % (echo_line(session),))
        typ(session, b"\x07")
        finish(session, "t12b")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t13_ido_off_legacy_matching(home, work):
    """ido-mode = 0 keeps the legacy case sensitive glob matching of the
    CF_IDO sources, ido-mode = 1 makes them case insensitive."""
    # (a) ido-mode = 0: legacy matching only
    session = start(home, work, extra=("+eval", "ido-mode = 0;"))
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "find-W", 1.0)
        check("Select a command:" not in screen_text(session),
              "a popup was opened while typing with ido-mode = 0")
        typ(session, TAB, 1.0)
        check("Select a command:" not in screen_text(session),
              "'find-W' matched a command with ido-mode = 0: the legacy "
              "matching is case sensitive")
        check(echo_line(session) == "Command: find-W",
              "the input was modified with ido-mode = 0: %r"
              % (echo_line(session),))
        typ(session, b"\x07\x07")
        session.pump(0.5)

        # the legacy glob pattern still matches commands with ido-mode = 0
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "*window*", 1.0)
        typ(session, TAB, 1.0)
        check("Select a command:" in screen_text(session),
              "the legacy glob pattern no longer matches with ido-mode = 0")
        typ(session, b"\x07\x07")
        session.pump(0.5)
        finish(session, "t13a")
    finally:
        if session.alive():
            session.kill()
        session.close()

    # (b) ido-mode = 1: the same input matches case insensitively
    session = start(home, work)
    try:
        session.write(MX)
        check(session.expect("Command:", timeout=10), "M-x prompt missing")
        typ(session, "find-W", 1.0)
        check("Select a command:" in screen_text(session),
              "ido mode did not match 'find-W' case insensitively")
        check("find-window-up" in screen_text(session),
              "the case insensitive match is not listed")
        typ(session, b"\x07\x07")
        session.pump(0.5)
        finish(session, "t13b")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t14_delete_refilters(home, work):
    """DEL and C-d drop the inline preview, delete as before and refilter
    the popup so that it matches the remaining input."""
    session = start(home, work)
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "qu", 1.2)
        check(echo_line(session) == "Find file: %s/qu" % work,
              "the typed input was modified: %r" % (echo_line(session),))
        check("Select a file:" in screen_text(session),
              "no file popup appeared while typing")
        check("qemacs.c" not in screen_text(session),
              "the popup is not filtered to 'qu'")

        # (a) DEL after a C-n preview: restore, delete one character, refilter
        typ(session, CN, 0.8)
        check(echo_line(session) == "Find file: %s/quickstart.txt" % work,
              "C-n did not preview a candidate: %r" % (echo_line(session),))
        typ(session, DEL, 1.0)
        check(echo_line(session) == "Find file: %s/q" % work,
              "DEL did not restore the input and delete one character: %r"
              % (echo_line(session),))
        check("qemacs.c" in screen_text(session),
              "the popup was not refiltered after DEL")

        # (b) C-d deletes at point and refilters too
        typ(session, b"\x1b[D", 0.5)            # left: point before 'q'
        typ(session, b"\x04", 1.0)             # C-d: delete 'q'
        check(echo_line(session) == "Find file: %s/" % work,
              "C-d did not delete the character at point: %r"
              % (echo_line(session),))
        check("qemacs.c" in screen_text(session),
              "the popup was not refiltered after C-d")
        typ(session, b"\x07\x07")
        session.pump(0.5)
        finish(session, "t14")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t15_abort_while_previewing(home, work):
    """C-g while a candidate is previewed exits the minibuffer cleanly."""
    session = start(home, work)
    try:
        session.write(FIND_FILE)
        check(session.expect("Find file:", timeout=10),
              "find-file prompt missing")
        typ(session, "q", 1.2)
        typ(session, CN, 0.8)
        check(echo_line(session) == "Find file: %s/query.py" % work,
              "C-n did not preview a candidate: %r" % (echo_line(session),))
        typ(session, b"\x07", 1.5)
        check("Select a file:" not in screen_text(session),
              "the popup survived the abort")
        check("Canceled." in echo_line(session),
              "the abort was not reported: %r" % (echo_line(session),))
        check("*scratch*" in mode_line(session),
              "the editor did not return to the previous buffer: %r"
              % (mode_line(session),))
        check(session.alive(), "the editor died on the abort")
        finish(session, "t15")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t16_mode_source(home, work):
    """The mode completion source filters incrementally too."""
    session = start(home, work)
    try:
        mx(session, "set-mode", 1.0)
        check(session.expect("Set mode:", timeout=10),
              "set-mode did not prompt for a mode")
        typ(session, "c", 1.2)
        check("Select a mode: (" in screen_text(session),
              "no filtered popup appeared for the mode source: %r"
              % ([l for l in session.screen.lines() if "Select a" in l],))
        check(echo_line(session) == "Set mode: c",
              "the typed input was modified: %r" % (echo_line(session),))
        typ(session, "al", 1.0)
        check(echo_line(session) == "Set mode: calc",
              "the unique mode was not completed: %r" % (echo_line(session),))
        check("Select a mode:" not in screen_text(session),
              "the popup was left open after a unique mode match")
        typ(session, b"\x07\x07")
        session.pump(0.5)
        finish(session, "t16")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t17_dir_source(home, work):
    """The dir completion source filters incrementally and only lists
    directories."""
    for name in ("alpha", "alpine", "beta"):
        os.makedirs(os.path.join(work, name), exist_ok=True)
    session = start(home, work)
    try:
        mx(session, "cd", 1.0)
        check(session.expect("Change default directory:", timeout=10),
              "cd did not prompt for a directory")
        typ(session, "al", 1.2)
        check("Select a dir: (2 of 2)" in screen_text(session),
              "the dir popup is not filtered: %r"
              % ([l for l in session.screen.lines() if "Select a" in l],))
        check("qemacs.c" not in screen_text(session),
              "the dir popup lists plain files")
        typ(session, CN, 0.8)
        check(echo_line(session) == "Change default directory: %s/alpine/" % work,
              "C-n did not preview the next directory: %r"
              % (echo_line(session),))
        session.write(RET)
        session.pump(1.0)
        check("alpine" in echo_line(session),
              "RET did not change the current directory: %r"
              % (echo_line(session),))
        finish(session, "t17")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t18_write_file_new_name(home, work):
    """write-file keeps the typed name when no popup entry was selected."""
    session = start(home, work)
    try:
        session.write(b"\x0a\x17")             # C-j C-w: write-file
        check(session.expect("Write file:", timeout=10),
              "write-file prompt missing")
        typ(session, "q", 1.2)
        check("Select a file:" in screen_text(session),
              "no file popup appeared while typing")
        session.write(RET)
        session.pump(1.5)
        check(os.path.exists(os.path.join(work, "q")),
              "RET wrote to a popup entry that was never selected: %r"
              % (sorted(os.listdir(work)),))
        finish(session, "t18")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t19_cycle_candidates(home, work):
    """C-s/C-r wrap both ways and RET accepts the selected candidate."""
    session = start(home, work)
    try:
        typ(session, FIND_FILE)
        check("Select a file:" not in screen_text(session),
              "find-file opened the popup before cycling")
        for key, name in ((CR, "quickstart.txt"), (CS, "qemacs.c"),
                          (CS, "query.py"), (CR, "qemacs.c"),
                          (CR, "quickstart.txt")):
            typ(session, key)
            check(echo_line(session) == "Find file: %s/%s" % (work, name),
                  "cycling did not preview %s: %r" % (name, echo_line(session)))
        typ(session, RET, 1.0)
        check("quickstart.txt fixture" in screen_text(session),
              "RET did not open the candidate selected by C-r")
        finish(session, "t19")
    finally:
        if session.alive():
            session.kill()
        session.close()


def t20_manual_popup(home, work):
    """C-o lists candidates on demand without expanding the input."""
    session = start(home, work)
    try:
        typ(session, FIND_FILE)
        before = echo_line(session)
        typ(session, CO)
        check("Select a file: (3 of 3)" in screen_text(session),
              "C-o did not list candidates with an empty filename")
        check(echo_line(session) == before,
              "C-o changed the input: %r" % echo_line(session))
        typ(session, "qe")
        check(echo_line(session) == "Find file: %s/qemacs.c" % work,
              "the sole match was not previewed while typing")
        typ(session, CO)
        check("Select a file: (1 of 1)" in screen_text(session),
              "C-o did not list the sole match")
        check(echo_line(session) == "Find file: %s/qe" % work,
              "C-o did not restore the original input: %r" % echo_line(session))
        typ(session, CS)
        check(echo_line(session) == "Find file: %s/qemacs.c" % work,
              "C-s did not select the sole match")
        typ(session, CO)
        check(echo_line(session) == "Find file: %s/qemacs.c" % work,
              "C-o unexpectedly changed the selection in an open popup")
        typ(session, b"\x07")
        finish(session, "t20")
    finally:
        if session.alive():
            session.kill()
        session.close()


TESTS = [
    ("t01_mx_popup_cap_and_caption", t01_mx_popup_cap_and_caption),
    ("t02_mx_keeps_input_no_lcp", t02_mx_keeps_input_no_lcp),
    ("t03_mx_unique_autocomplete", t03_mx_unique_autocomplete),
    ("t04_mx_no_match_keeps_text", t04_mx_no_match_keeps_text),
    ("t05_tab_lcp_unchanged", t05_tab_lcp_unchanged),
    ("t06_cn_preview_and_ret", t06_cn_preview_and_ret),
    ("t07_cxb_history_vs_select", t07_cxb_history_vs_select),
    ("t08_find_file_new_name_no_commit", t08_find_file_new_name_no_commit),
    ("t09_non_ido_sources_unchanged", t09_non_ido_sources_unchanged),
    ("t10_ido_off_is_legacy", t10_ido_off_is_legacy),
    ("t11_flex_subsequence", t11_flex_subsequence),
    ("t12_flex_typing_no_recursion", t12_flex_typing_no_recursion),
    ("t13_ido_off_legacy_matching", t13_ido_off_legacy_matching),
    ("t14_delete_refilters", t14_delete_refilters),
    ("t15_abort_while_previewing", t15_abort_while_previewing),
    ("t16_mode_source", t16_mode_source),
    ("t17_dir_source", t17_dir_source),
    ("t18_write_file_new_name", t18_write_file_new_name),
    ("t19_cycle_candidates", t19_cycle_candidates),
    ("t20_manual_popup", t20_manual_popup),
]


def main(argv):
    global VERBOSE
    VERBOSE = "-v" in argv or "--verbose" in argv
    wanted = [a for a in argv if not a.startswith("-")]
    if not os.path.exists(QE):
        print("test_pty_ido.py: missing %s (run 'make qe')" % QE,
              file=sys.stderr)
        return 2

    failed = []
    count = 0
    for name, func in TESTS:
        if wanted and not any(w in name for w in wanted):
            continue
        count += 1
        print("RUN  %s" % name, flush=True)
        tmp = tempfile.mkdtemp(prefix="qe-ido.")
        try:
            run_test_body(func, tmp, name)
            print("PASS %s" % name, flush=True)
        except Failure as exc:
            print("FAIL %s: %s" % (name, exc), flush=True)
            failed.append(name)
        except Exception as exc:                  # noqa: BLE001 - report all
            print("FAIL %s: unexpected %s: %s"
                  % (name, type(exc).__name__, exc), flush=True)
            if VERBOSE:
                traceback.print_exc()
            failed.append(name)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    if failed:
        print("----")
        print("%d passed, %d failed: %s"
              % (count - len(failed), len(failed), ", ".join(failed)),
              file=sys.stderr)
        return 1
    print("----")
    print("%d passed, 0 failed" % count)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
