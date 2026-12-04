#!/bin/bash
#
# PTY end-to-end driver for the ido style minibuffer completion.
#
# tests/ido/test_pty_ido.py drives the repository ./qe binary under a real
# PTY with an isolated temporary HOME and a fresh fixture directory, so the
# suite can be run repeatedly and never touches the user's files.
#
# Usage:  bash tests/ido/run.sh [-v] [name-filter...]
#
# Exit status: 0 when every test passed, 1 otherwise, 2 when ./qe is
# missing (run 'make qe' first).
#
set -u

root=$(cd "$(dirname "$0")/../.." && pwd)
qe_bin=$root/qe

if [ ! -x "$qe_bin" ]; then
    echo "run.sh: $qe_bin not found, run 'make qe' first" >&2
    exit 2
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "run.sh: python3 not found" >&2
    exit 2
fi

exec env PYTHONDONTWRITEBYTECODE=1 \
    python3 "$root/tests/ido/test_pty_ido.py" "$@"
