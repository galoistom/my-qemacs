#!/bin/bash
#
# Headless end-to-end driver for the s7 Scheme bridge plugin.
#
# Each case file (tests/s7/cases/*.qe) is a qescript (C-like) script that
# drives the *repository* ./qe binary and writes its result into the buffer
# of a scratch file.  Three gates are checked per case:
#
#   1. exit status is 0
#   2. the saved buffer matches tests/s7/cases/<name>.expected
#   3. stderr is empty (no s7 output ever reaches the process tty)
#
# Usage:  bash tests/s7/run.sh [filter]
#
# The filter is a substring matched against case names (e.g. 04 or "repl").
# If the plugin has not been built yet it is built first.
#
set -u

root=$(cd "$(dirname "$0")/../.." && pwd)
qe_bin=$root/qe
plugin=$root/plugins/s7/s7bridge.so
core=$root/plugins/s7/lib/qe-core.scm
cases_dir=$root/tests/s7/cases
fixtures=$root/tests/s7/fixtures

filter=${1:-}
timeout_secs=${S7_TEST_TIMEOUT:-25}

if [ ! -x "$qe_bin" ]; then
    echo "run.sh: $qe_bin not found, run 'make qe' first" >&2
    exit 2
fi

# ./configure --enable-s7 compiles s7 into ./qe; the plugin is then optional
static_s7=no
if nm -D "$qe_bin" 2>/dev/null | grep -q "qe_s7_builtin_marker"; then
    static_s7=yes
fi
if [ "$static_s7" = no ] && [ ! -f "$plugin" ]; then
    echo "run.sh: $plugin not found, building it"
    make -C "$root/plugins/s7" >/dev/null || exit 2
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/qe-s7-test.XXXXXX") || exit 2
cleanup() { rm -rf "$tmp"; }
trap cleanup EXIT INT TERM

home=$tmp/home
mkdir -p "$home/.qe"
[ "$static_s7" = no ] && cp "$plugin" "$home/.qe/"
[ -f "$core" ] && cp "$core" "$home/.qe/"

pass=0
fail=0
failed_names=""

for case in "$cases_dir"/*.qe; do
    [ -f "$case" ] || continue
    name=$(basename "$case" .qe)
    if [ -n "$filter" ] && [[ "$name" != *"$filter"* ]]; then
        continue
    fi
    expected=$cases_dir/$name.expected
    out=$tmp/$name.out
    : > "$out"

    # isolated HOME so nothing is ever written to ~/.qe
    ( cd "$fixtures" && HOME=$home timeout "$timeout_secs" \
        "$qe_bin" -nw -q "$out" +load "$case" </dev/null \
        >"$tmp/$name.stdout" 2>"$tmp/$name.stderr" )
    rc=$?

    status=ok
    detail=""
    if [ "$rc" -ne 0 ]; then
        status=fail
        detail="exit status $rc"
    fi
    if [ "$status" = ok ] && [ -f "$expected" ]; then
        if ! diff -u "$expected" "$out" >"$tmp/$name.diff" 2>&1; then
            status=fail
            detail="output mismatch"
        fi
    fi
    if [ "$status" = ok ] && [ -s "$tmp/$name.stderr" ]; then
        status=fail
        detail="stderr not empty"
    fi

    if [ "$status" = ok ]; then
        pass=$((pass + 1))
        echo "PASS $name"
    else
        fail=$((fail + 1))
        failed_names="$failed_names $name"
        echo "FAIL $name ($detail)"
        if [ -n "$detail" ] && [ -f "$tmp/$name.diff" ]; then
            sed 's/^/     /' "$tmp/$name.diff" | head -20
        fi
        if [ -s "$tmp/$name.stderr" ]; then
            sed 's/^/     stderr: /' "$tmp/$name.stderr" | head -10
        fi
    fi
done

echo "----"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ] || { echo "failed:$failed_names"; exit 1; }
exit 0
