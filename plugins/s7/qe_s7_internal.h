/*
 * QEmacs s7 Scheme bridge - internal ABI contract
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * This header is FROZEN after Wave 0.  All Wave 1 / Wave 2 worktrees read
 * this file and must not change struct layouts or function signatures.
 *
 * Ownership map (see notes/s7-scheme-plan.md section 4.2):
 *   qe_s7.c       L0 runtime, ports, errors, interrupts, eval commands
 *   qe_s7_cmd.c   L1 qe-cmd / qe-define-command / key bindings
 *   qe_s7_prim.c  L2 editor primitives (buffer/search/regex/var/ui/timer)
 *   qe_s7_hooks.c Scheme hook binding + native .scm config loaders
 *   qe_s7_repl.c  *scheme* interactive REPL mode
 */

#ifndef QE_S7_INTERNAL_H
#define QE_S7_INTERNAL_H

#include <stdint.h>
#include <stdbool.h>

#include "qe.h"
#include "variables.h"
#include "s7.h"

/* maximum nested C -> Scheme -> C -> Scheme evaluation depth */
#define QE_S7_MAX_EVAL_DEPTH   16

/* "QES7": guards against a stale s7bridge.so loaded by a newer ./qe */
#define QE_S7_ABI_MAGIC        0x51455337u

typedef struct QES7State {
    uint32_t abi_magic;
    size_t qe_state_size;
    size_t edit_state_size;
    QEmacsState *qs;
    s7_scheme *sc;
    int initialized;
    int eval_depth;
    int interrupted;            /* 0 = none, 1 = C-g / SIGINT, 2 = timeout */
    int eval_start_ms;
    int eval_timeout_ms;        /* registered var: s7-eval-timeout-ms */
    int auto_load_core;         /* registered var: s7-auto-load-core */

    /* GC root table: integer id -> protected s7 object */
    s7_pointer gc_table;
    s7_int gc_table_loc;
    int64_t next_gc_id;

    /* Redirected stdout / stderr ports & capture buffers */
    s7_pointer out_port;
    s7_pointer err_port;
    s7_int out_port_loc;
    s7_int err_port_loc;
    DynBuf out_buf;
    DynBuf err_buf;

    /* Non-NULL while *scheme* REPL is evaluating directly into buffer */
    EditBuffer *repl_buf;
    int last_eval_ok;

    /* Scheme error handler procedure (protected), set by qe_s7_ensure_init */
    s7_pointer err_handler;
    s7_int err_handler_loc;

    /* protected thunks used by the safe evaluation entry points */
    s7_pointer eval_thunk;
    s7_pointer eval_load_thunk;
    s7_pointer eval_call_thunk;

    /* private: bytes collected by the last error handler invocation */
    DynBuf last_error;
} QES7State;

/* ---- L0 Runtime API (implemented in qe_s7.c) ---- */
QES7State *qe_s7_state(void);
int qe_s7_ensure_init(QEmacsState *qs);
void qe_s7_shutdown(QEmacsState *qs);
EditState *qe_s7_cur_window(s7_scheme *sc);
EditState *qe_s7_require_window(s7_scheme *sc, const char *caller);

/* GC protection registry for callbacks, commands, hooks, timers */
int64_t qe_s7_gc_hold(s7_scheme *sc, s7_pointer obj);
s7_pointer qe_s7_gc_get(s7_scheme *sc, int64_t id);
void qe_s7_gc_release(s7_scheme *sc, int64_t id);

/* Interrupt & timeout check (TTY C-g + headless SIGINT + timeout) */
int qe_s7_check_interrupt(s7_scheme *sc);

/* Unified safe evaluation entrypoints (catch + port capture + error routing) */
int qe_s7_eval_string(EditState *s, const char *code, const char *filename,
                      int lineno, s7_pointer env, s7_pointer *out_val);
int qe_s7_load_file(EditState *s, const char *filename, s7_pointer env);
int qe_s7_call_proc(EditState *s, s7_pointer proc, s7_pointer args,
                    const char *context, s7_pointer *out_val);

/* Error formatting -> status line + *errors* buffer (safe "s7: " prefix) */
void qe_s7_report_error(EditState *s, const char *file, int line,
                        const char *func, const char *msg,
                        const char *stacktrace);

/* Raise a Scheme error from a C primitive; never returns normally.
 * `type` is a catchable error type symbol name (e.g. "read-only-buffer");
 * `fmt`/... build the message with printf syntax. */
s7_pointer qe_s7_raise(s7_scheme *sc, const char *type,
                       const char *fmt, ...) qe__attr_printf(3, 4);

/* Return the current window, raising `caller`:no-window if there is none;
 * also raises `caller`:read-only-buffer when `require_writable` is set. */
EditState *qe_s7_require_writable(s7_scheme *sc, const char *caller);

/* Allocate a binary safe UTF-8 Scheme string for buffer range [start, stop).
 * Handles charsets and CRLF: the byte count may exceed stop - start. */
s7_pointer qe_s7_region_string(s7_scheme *sc, EditBuffer *b, int start, int stop);

/* Optional integer argument helper: accepts #f/s7_undefined as "absent". */
int qe_s7_opt_int(s7_scheme *sc, s7_pointer arg, int dflt, const char *caller);

/* Flush captured stdout/stderr to the *messages* buffer (never to the tty).
 * If `repl` is non-NULL the text is appended there instead. */
void qe_s7_drain_output(EditState *s, EditBuffer *repl);

/* Set the eval interrupt deadline helper (0 disables the timeout). */
void qe_s7_set_timeout(int ms);

/* ---- Submodule registration & lifecycle hooks ---- */

/* Implemented in qe_s7_cmd.c */
void qe_s7_register_cmd_primitives(QES7State *st);
void qe_s7_cmd_shutdown(QES7State *st);

/* Implemented in qe_s7_prim.c */
void qe_s7_register_editor_primitives(QES7State *st);
void qe_s7_prim_shutdown(QES7State *st);

/* Implemented in qe_s7_hooks.c */
void qe_s7_hooks_init(QEmacsState *qs);
void qe_s7_register_hook_primitives(QES7State *st);
void qe_s7_hooks_shutdown(QES7State *st);

/* Implemented in qe_s7_repl.c */
void qe_s7_repl_init(QEmacsState *qs);
void qe_s7_repl_shutdown(QES7State *st);

#endif /* QE_S7_INTERNAL_H */
