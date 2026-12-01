#!/bin/bash
#
# Guarded headless QEmacs runner for s7 bridge work.
#
# Every invocation gets: an isolated HOME (so nothing touches ~/.qe), the
# freshly built plugin, a throwaway output buffer, a hard timeout, and
# stdin redirected from /dev/null.  Use this instead of calling ./qe by
# hand: a script that errors out before `exit_qemacs();` would otherwise
# leave an interactive process behind (it used to spin at 100% CPU; the
# tty EOF handling was fixed, but a timeout is still the right habit).
#
# Usage:
#   tests/s7/batch.sh +load tests/s7/cases/07_buffer_utf8_ro.qe
#   tests/s7/batch.sh --s7-eval '(+ 1 2)' +load foo.scm
#   S7_BATCH_TIMEOUT=60 tests/s7/batch.sh +load slow-case.qe
#
set -u

root=$(cd "$(dirname "$0")/../.." && pwd)
qe_bin=$root/qe
plugin=$root/plugins/s7/s7bridge.so
core=$root/plugins/s7/lib/qe-core.scm

if [ ! -x "$qe_bin" ]; then
    echo "batch.sh: $qe_bin not found, run 'make qe' first" >&2
    exit 2
fi
static_s7=no
if nm -D "$qe_bin" 2>/dev/null | grep -q "qe_s7_builtin_marker"; then
    static_s7=yes
fi
if [ "$static_s7" = no ] && [ ! -f "$plugin" ]; then
    make -C "$root/plugins/s7" >/dev/null || exit 2
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/qe-s7-batch.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp/home/.qe"
[ "$static_s7" = no ] && cp "$plugin" "$tmp/home/.qe/"
[ -f "$core" ] && cp "$core" "$tmp/home/.qe/"

timeout "${S7_BATCH_TIMEOUT:-30}" env HOME="$tmp/home" \
    "$qe_bin" -nw -q "$tmp/out" "$@" </dev/null \
    >"$tmp/stdout" 2>"$tmp/stderr"
rc=$?

echo "rc=$rc"
echo "--- buffer:"
cat "$tmp/out" 2>/dev/null
echo "--- stderr ($(stat -c%s "$tmp/stderr" 2>/dev/null || echo 0) bytes):"
cat "$tmp/stderr" 2>/dev/null
exit "$rc"
