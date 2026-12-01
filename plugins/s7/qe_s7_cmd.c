/*
 * QEmacs s7 Scheme bridge - L1 command bridge (Wave 1 / Agent B)
 *
 * Wave 0 stub: registration entry points only.  The real implementation of
 * qe-cmd / qe-define-command / key bindings lands in the wt-s7-cmd worktree.
 */

#include "qe_s7_internal.h"

void qe_s7_register_cmd_primitives(QES7State *st)
{
    (void)st;
}

void qe_s7_cmd_shutdown(QES7State *st)
{
    (void)st;
}
