/*
 * QEmacs s7 Scheme bridge - L0 runtime
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * This file owns: module entry point, lazy s7 initialization, output port
 * redirection, error capture and reporting, C-g / SIGINT / timeout
 * interruption, GC roots and the s7-* interactive commands.
 */

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "qe_s7_internal.h"

static QES7State s7_state;

QES7State *qe_s7_state(void)
{
    return &s7_state;
}

static int now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int)((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/***************************************************************/
/* GC root registry                                            */

static void gc_table_init(s7_scheme *sc)
{
    QES7State *st = qe_s7_state();

    st->gc_table = s7_make_hash_table(sc, 64);
    st->gc_table_loc = s7_gc_protect(sc, st->gc_table);
}

int64_t qe_s7_gc_hold(s7_scheme *sc, s7_pointer obj)
{
    QES7State *st = qe_s7_state();
    int64_t id;

    if (!st->initialized || !st->gc_table)
        return 0;
    id = ++st->next_gc_id;
    s7_hash_table_set(sc, st->gc_table, s7_make_integer(sc, id), obj);
    return id;
}

s7_pointer qe_s7_gc_get(s7_scheme *sc, int64_t id)
{
    QES7State *st = qe_s7_state();
    s7_pointer val;

    if (!st->initialized || !st->gc_table || id <= 0)
        return s7_undefined(sc);
    val = s7_hash_table_ref(sc, st->gc_table, s7_make_integer(sc, id));
    if (!val)
        return s7_undefined(sc);
    return val;
}

void qe_s7_gc_release(s7_scheme *sc, int64_t id)
{
    QES7State *st = qe_s7_state();

    if (!st->initialized || !st->gc_table || id <= 0)
        return;
    s7_hash_table_set(sc, st->gc_table, s7_make_integer(sc, id), s7_f(sc));
}

/***************************************************************/
/* Port redirection: nothing may ever reach the process tty    */

static void s7_port_write(s7_scheme *sc, uint8_t c, s7_pointer port)
{
    QES7State *st = qe_s7_state();

    if (port == st->err_port)
        dbuf_putc(&st->err_buf, c);
    else
        dbuf_putc(&st->out_buf, c);
}

/***************************************************************/
/* Window helpers                                              */

EditState *qe_s7_cur_window(s7_scheme *sc)
{
    QES7State *st = qe_s7_state();

    (void)sc;
    if (!st->qs)
        return NULL;
    return st->qs->active_window;
}

static void qe_s7_drain_dbuf(EditBuffer *b, DynBuf *db)
{
    if (!b || db->size == 0)
        return;
    eb_write(b, b->total_size, db->buf, db->size);
    db->size = 0;
}

void qe_s7_drain_output(EditState *s, EditBuffer *repl)
{
    QES7State *st = qe_s7_state();
    EditBuffer *target = repl;

    if (!st->initialized)
        return;
    if (!target && s && s->qs)
        target = qe_new_buffer(s->qs, "*messages*", BC_REUSE | BF_UTF8);
    if (!target) {
        st->out_buf.size = 0;
        st->err_buf.size = 0;
        return;
    }
    qe_s7_drain_dbuf(target, &st->out_buf);
    qe_s7_drain_dbuf(target, &st->err_buf);
}

/***************************************************************/
/* Error reporting                                             */

void qe_s7_report_error(EditState *s, const char *file, int line,
                        const char *func, const char *msg,
                        const char *stacktrace)
{
    QEmacsState *qs;
    QErrorContext ec;
    const char *p = msg ? msg : "error";

    if (!s || !s->qs) {
        fprintf(stderr, "qe-s7: %s\n", p);
        return;
    }
    qs = s->qs;
    ec = qs->ec;
    qs->ec.function = func;
    qs->ec.filename = file;
    qs->ec.lineno = line;
    /* '\006' routes to *errors*, '!' forces display, avoid '~' prefix
       which put_status would treat as "silent". */
    put_error(s, "s7: %s", p);
    if (stacktrace && *stacktrace) {
        EditBuffer *errb = qe_new_buffer(qs, "*errors*", BC_REUSE | BF_UTF8);
        if (errb)
            eb_printf(errb, "%s\n", stacktrace);
    }
    qs->ec = ec;
}

s7_pointer qe_s7_raise(s7_scheme *sc, const char *type, const char *fmt, ...)
{
    char buf[MAX_SCREEN_WIDTH];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    return s7_error(sc, s7_make_symbol(sc, type),
                    s7_list(sc, 1, s7_make_string(sc, buf)));
}

EditState *qe_s7_require_window(s7_scheme *sc, const char *caller)
{
    EditState *s = qe_s7_cur_window(sc);

    if (!s)
        qe_s7_raise(sc, "no-window", "%s: no active window", caller);
    return s;
}

EditState *qe_s7_require_writable(s7_scheme *sc, const char *caller)
{
    EditState *s = qe_s7_require_window(sc, caller);

    if (s && (s->b->flags & BF_READONLY))
        qe_s7_raise(sc, "read-only-buffer", "%s: buffer is read only", caller);
    return s;
}

int qe_s7_opt_int(s7_scheme *sc, s7_pointer arg, int dflt, const char *caller)
{
    if (arg == s7_undefined(sc) || arg == s7_f(sc))
        return dflt;
    if (!s7_is_integer(arg))
        qe_s7_raise(sc, "wrong-type-arg",
                    "%s: integer expected, got %s", caller,
                    s7_object_to_c_string(sc, arg));
    return (int)s7_integer(arg);
}

s7_pointer qe_s7_region_string(s7_scheme *sc, EditBuffer *b, int start, int stop)
{
    char *buf;
    int len;

    if (!b)
        return s7_make_string_with_length(sc, "", 0);
    if (start > stop) {
        int tmp = start;
        start = stop;
        stop = tmp;
    }
    if (start < 0)
        start = 0;
    if (stop > b->total_size)
        stop = b->total_size;
    if (stop < start)
        stop = start;

    len = eb_get_region_content_size(b, start, stop);
    if (len < 0)
        len = 0;
    buf = qe_malloc_array(char, len + 1);
    if (!buf)
        return s7_make_string_with_length(sc, "", 0);
    len = eb_get_region_contents(b, start, stop, buf, len + 1, 0);
    if (len < 0)
        len = 0;
    {
        s7_pointer res = s7_make_string_with_length(sc, buf, len);
        qe_free(&buf);
        return res;
    }
}

/***************************************************************/
/* Interrupt & timeout handling                                */

static void qe_s7_begin_hook_cb(s7_scheme *sc, bool *val)
{
    if (qe_s7_check_interrupt(sc))
        *val = true;
}

void qe_s7_set_timeout(int ms)
{
    QES7State *st = qe_s7_state();

    st->eval_timeout_ms = ms;
    st->eval_start_ms = now_ms();
    st->interrupted = 0;
}

int qe_s7_check_interrupt(s7_scheme *sc)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;

    if (!st->initialized)
        return 0;
    if (st->interrupted)
        return 1;

    if (qs) {
        int elapsed = now_ms() - st->eval_start_ms;

        /* 150ms grace period so typeahead does not abort short evals */
        if (elapsed > 150 && qe__fast_test_event_poll_flag) {
            qe__fast_test_event_poll_flag = 0;
            if (qe__is_user_input_pending()) {
                if (qs->screen && qs->screen->dpy.name
                &&  strequal(qs->screen->dpy.name, "tty")
                &&  qs->screen->STDIN) {
                    int ch = getc(qs->screen->STDIN);
                    if (ch == 0x07) {
                        st->interrupted = 1;
                        return 1;
                    }
                    if (ch != EOF)
                        qe_unget_key(qs, ch);
                }
            }
        }
    }
    if (st->eval_timeout_ms > 0
    &&  now_ms() - st->eval_start_ms > st->eval_timeout_ms) {
        st->interrupted = 2;
        return 1;
    }
    return 0;
}

/***************************************************************/
/* Safe evaluation entry points                                */

/* pending operands for the C thunks below; s7 GC cannot see these
   statics, so they are held in the GC registry for the duration */
static const char *pending_code;
static const char *pending_file;
static s7_pointer pending_proc;
static s7_pointer pending_args;
static int64_t pending_proc_id;
static int64_t pending_args_id;

static s7_pointer g_thunk_eval(s7_scheme *sc, s7_pointer args)
{
    (void)args;
    return s7_eval_c_string(sc, pending_code);
}

static s7_pointer g_thunk_load(s7_scheme *sc, s7_pointer args)
{
    s7_pointer res;

    (void)args;
    res = s7_load(sc, pending_file);
    if (!res)
        return s7_f(sc);
    return res;
}

static s7_pointer g_thunk_call(s7_scheme *sc, s7_pointer args)
{
    (void)args;
    return s7_call(sc, pending_proc, pending_args);
}

static const char *error_location(s7_scheme *sc, int *linep)
{
    static char file[MAX_FILENAME_SIZE];
    s7_pointer v;

    *linep = 0;
    file[0] = '\0';
    v = s7_name_to_value(sc, "error-line");
    if (s7_is_integer(v))
        *linep = (int)s7_integer(v);
    v = s7_name_to_value(sc, "error-file");
    if (s7_is_string(v))
        pstrcpy(file, sizeof(file), s7_string(v));
    return file[0] ? file : NULL;
}

static s7_pointer g_error_handler(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    s7_pointer info = s7_is_pair(args) ? s7_cadr(args) : args;
    const char *msg = NULL;

    st->last_eval_ok = 0;
    st->last_error.size = 0;
    if (s7_is_string(info)) {
        msg = s7_string(info);
    } else if (s7_is_pair(info)) {
        /* an error is signalled as (message irritant...) */
        msg = s7_format(sc, info);
    } else if (info == s7_t(sc)) {
        msg = "error";
    } else {
        msg = s7_object_to_c_string(sc, info);
    }
    if (msg)
        dbuf_putstr(&st->last_error, msg);
    if (st->last_error.size == 0)
        dbuf_putstr(&st->last_error, "s7 error");
    return s7_f(sc);
}

static void push_eval(EditState *s)
{
    QES7State *st = qe_s7_state();

    st->eval_depth++;
    st->last_eval_ok = 1;
    st->last_error.size = 0;
    qe_s7_set_timeout(st->eval_timeout_ms);
    qe_s7_drain_output(s, st->repl_buf);
}

/* Called after a s7_call_with_catch.  Returns 1 if evaluation succeeded. */
static int pop_eval(EditState *s, s7_pointer val, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    int ok = st->last_eval_ok;
    QEmacsState *qs = st->qs;

    if (!ok && !st->interrupted) {
        const char *fname = NULL;
        int line = 0;
        const char *stack = NULL;
        s7_pointer stp;

        if (st->sc) {
            fname = error_location(st->sc, &line);
            stp = s7_stacktrace(st->sc);
            if (s7_is_string(stp))
                stack = s7_string(stp);
            if (stack && (*stack == '\0' || strequal(stack, "#f")))
                stack = NULL;
        }
        qe_s7_report_error(s, fname ? fname : "<s7>", line, "s7-eval",
                           st->last_error.buf ? cs8(st->last_error.buf)
                                              : "error", stack);
    }
    qe_s7_drain_output(s, st->repl_buf);
    st->eval_depth--;
    if (qs)
        qe_check_window(qs, &s);
    if (out_val)
        *out_val = val;
    return ok;
}

static int evaluate(EditState *s, s7_pointer thunk,
                    const char *filename, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    s7_pointer val;

    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    if (st->eval_depth >= QE_S7_MAX_EVAL_DEPTH) {
        qe_s7_report_error(s, filename, 0, "s7-eval", "max eval depth reached",
                           NULL);
        st->last_eval_ok = 0;
        if (out_val)
            *out_val = s7_f(st->sc);
        return 0;
    }
    push_eval(s);
    val = s7_call_with_catch(st->sc, s7_t(st->sc), thunk, st->err_handler);
    return pop_eval(s, val, out_val);
}

int qe_s7_eval_string(EditState *s, const char *code, const char *filename,
                      int lineno, s7_pointer env, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    char *src;
    int len;

    (void)lineno;
    (void)env;
    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    /* s7_eval_c_string handles a single form: wrap multiple forms */
    len = strlen(code);
    src = qe_malloc_array(char, len + 16);
    if (!src)
        return 0;
    snprintf(src, len + 16, "(begin %s\n)", code);
    pending_code = src;
    {
        int ok = evaluate(s, st->eval_thunk, filename, out_val);
        qe_free(&src);
        pending_code = NULL;
        return ok;
    }
}

int qe_s7_load_file(EditState *s, const char *filename, s7_pointer env)
{
    QES7State *st = qe_s7_state();

    (void)env;
    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    pending_file = filename;
    {
        int ok = evaluate(s, st->eval_load_thunk, filename, NULL);
        pending_file = NULL;
        return ok;
    }
}

int qe_s7_call_proc(EditState *s, s7_pointer proc, s7_pointer args,
                    const char *context, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();

    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    pending_proc = proc;
    pending_args = args;
    pending_proc_id = qe_s7_gc_hold(st->sc, proc);
    pending_args_id = qe_s7_gc_hold(st->sc, args);
    {
        int ok = evaluate(s, st->eval_call_thunk, context, out_val);
        qe_s7_gc_release(st->sc, pending_proc_id);
        qe_s7_gc_release(st->sc, pending_args_id);
        pending_proc_id = pending_args_id = 0;
        pending_proc = NULL;
        pending_args = NULL;
        return ok;
    }
}

/***************************************************************/
/* Interactive commands                                        */

static void s7_insert_result(EditState *s, s7_pointer val)
{
    QES7State *st = qe_s7_state();
    s7_pointer str;
    char *buf;

    if (!val || !st->sc)
        return;
    if (st->repl_buf) {
        /* REPL owns the display of the result value */
        return;
    }
    str = s7_object_to_string(st->sc, val, false);
    buf = qe_strdup(s7_is_string(str) ? s7_string(str) : "");
    s->offset += eb_insert_utf8_buf(s->b, s->offset, buf, strlen(buf));
    qe_free(&buf);
}

static void do_s7_eval(EditState *s, const char *code, int argval)
{
    QES7State *st = qe_s7_state();
    s7_pointer val = NULL;

    if (argval != NO_ARG && argval > 0 && check_read_only(s))
        return;
    if (!qe_s7_eval_string(s, code, "<string>", 1, NULL, &val))
        return;
    if (argval != NO_ARG && argval > 0) {
        s7_insert_result(s, val);
    } else {
        s7_pointer str = s7_object_to_string(st->sc, val, false);
        put_status(s, "-> %s", s7_is_string(str) ? s7_string(str) : "");
    }
}

static void do_s7_load(EditState *s, const char *filename)
{
    if (!qe_s7_load_file(s, filename, NULL)) {
        /* error already reported */
    }
}

static void do_s7_eval_region(EditState *s, int argval)
{
    EditBuffer *b = s->b;
    int start = b->mark, stop = s->offset;
    char *buf;
    int len;

    s->region_style = 0;
    if (start > stop) {
        int tmp = start;
        start = stop;
        stop = tmp;
    }
    len = eb_get_region_content_size(b, start, stop);
    buf = qe_malloc_array(char, len + 1);
    if (!buf)
        return;
    len = eb_get_region_contents(b, start, stop, buf, len + 1, 0);
    if (len < 0)
        len = 0;
    buf[len] = '\0';
    if (argval != NO_ARG && !check_read_only(s))
        eb_delete_range(b, start, stop);
    do_s7_eval(s, buf, argval == NO_ARG ? 0 : argval);
    qe_free(&buf);
}

static void do_s7_eval_buffer(EditState *s, int argval)
{
    EditBuffer *b = s->b;
    char *buf;
    int len;

    len = eb_get_region_content_size(b, 0, b->total_size);
    buf = qe_malloc_array(char, len + 1);
    if (!buf)
        return;
    len = eb_get_region_contents(b, 0, b->total_size, buf, len + 1, 0);
    if (len < 0)
        len = 0;
    buf[len] = '\0';
    do_s7_eval(s, buf, argval == NO_ARG ? 0 : argval);
    qe_free(&buf);
}

/* Find the S-expression ending at point: scan backwards for the matching
   open paren.  Good enough for the common case; REPL/hooks do not use it. */
static int s7_prev_sexp(EditBuffer *b, int offset, int *startp)
{
    int pos = offset, depth = 0;

    /* skip trailing whitespace */
    while (pos > 0) {
        int prev = eb_prev(b, pos);
        int next;
        char32_t ch = eb_nextc(b, prev, &next);
        if (!isspace((int)ch))
            break;
        pos = prev;
    }
    while (pos > 0) {
        int prev = eb_prev(b, pos);
        int next;
        char32_t ch = eb_nextc(b, prev, &next);

        if (ch == ')') {
            depth++;
        } else if (ch == '(') {
            if (depth == 0) {
                *startp = prev;
                return offset;
            }
            depth--;
        }
        pos = prev;
    }
    *startp = 0;
    return offset;
}

static void do_s7_eval_last_sexp(EditState *s, int argval)
{
    EditBuffer *b = s->b;
    int start = s->offset, end = s->offset;
    char *buf;
    int len;

    end = s7_prev_sexp(b, s->offset, &start);
    len = eb_get_region_content_size(b, start, end);
    if (len <= 0) {
        put_status(s, "s7: no sexp before point");
        return;
    }
    buf = qe_malloc_array(char, len + 1);
    if (!buf)
        return;
    len = eb_get_region_contents(b, start, end, buf, len + 1, 0);
    if (len < 0)
        len = 0;
    buf[len] = '\0';
    do_s7_eval(s, buf, argval == NO_ARG ? 0 : argval);
    qe_free(&buf);
}

static const CmdDef s7_commands[] = {
    CMD2("s7-eval", "",
         "Evaluate a Scheme expression",
         do_s7_eval, ESsi, "s{Expression: }[.symbol]|expression|P")
    CMD2("s7-load", "",
         "Load a Scheme file",
         do_s7_load, ESs, "s{File: }|file|")
    CMD2("s7-eval-region", "",
         "Evaluate the region as Scheme",
         do_s7_eval_region, ESi, "P")
    CMD2("s7-eval-buffer", "",
         "Evaluate the buffer as Scheme",
         do_s7_eval_buffer, ESi, "P")
    CMD2("s7-eval-last-sexp", "",
         "Evaluate the S-expression before point",
         do_s7_eval_last_sexp, ESi, "P")
};

/***************************************************************/
/* Variables                                                   */

static int s7_eval_timeout_ms = 0;
static int s7_auto_load_core = 1;

static QVarType s7_set_timeout_var(EditState *s, VarDef *vp, void *ptr,
                                   const char *str, int num);
static QVarType s7_set_autoload_var(EditState *s, VarDef *vp, void *ptr,
                                    const char *str, int num);

static VarDef s7_variables[] = {
    G_VAR_F("s7-eval-timeout-ms", s7_eval_timeout_ms, VAR_NUMBER, VAR_RW,
            s7_set_timeout_var,
            "s7 evaluation timeout in milliseconds (0 = no limit)")
    G_VAR_F("s7-auto-load-core", s7_auto_load_core, VAR_NUMBER, VAR_RW,
            s7_set_autoload_var,
            "load qe-core.scm on s7 startup (default 1)")
};

/* generic VAR_NUMBER setter mirroring variables.c:set_value_generic */
static QVarType s7_var_set_number(VarDef *vp, void *ptr,
                                  const char *str, int num)
{
    int *pnum = ptr;

    if (str) {
        const char *p;
        num = strtol_c(str, &p, 0);
        if (*p)
            return VAR_INVALID;
    }
    if (*pnum != num) {
        *pnum = num;
        vp->modified = 1;
    }
    return VAR_NUMBER;
}

static QVarType s7_set_timeout_var(EditState *s, VarDef *vp, void *ptr,
                                   const char *str, int num)
{
    QES7State *st = qe_s7_state();
    QVarType ret = s7_var_set_number(vp, ptr, str, num);

    (void)s;
    if (ret == VAR_NUMBER)
        st->eval_timeout_ms = *(int *)ptr;
    return ret;
}

static QVarType s7_set_autoload_var(EditState *s, VarDef *vp, void *ptr,
                                    const char *str, int num)
{
    QES7State *st = qe_s7_state();
    QVarType ret = s7_var_set_number(vp, ptr, str, num);

    (void)s;
    if (ret == VAR_NUMBER)
        st->auto_load_core = *(int *)ptr;
    return ret;
}

/***************************************************************/
/* Initialization                                              */

static int g_s7_module_init(QEmacsState *qs);

int qe_s7_ensure_init(QEmacsState *qs)
{
    QES7State *st = qe_s7_state();
    s7_scheme *sc;

    if (st->initialized)
        return 1;
    if (!qs)
        qs = st->qs;
    if (!qs)
        return 0;

    st->qs = qs;
    sc = s7_init();
    if (!sc) {
        qe_put_error(qs, "s7: could not initialize s7");
        return 0;
    }
    st->sc = sc;
    st->abi_magic = QE_S7_ABI_MAGIC;
    st->qe_state_size = sizeof(QEmacsState);
    st->edit_state_size = sizeof(EditState);
    st->initialized = 1;

    dbuf_init(&st->out_buf);
    dbuf_init(&st->err_buf);
    dbuf_init(&st->last_error);

    gc_table_init(sc);

    /* redirect stdout/stderr ports into memory buffers */
    st->out_port = s7_open_output_function(sc, s7_port_write);
    st->out_port_loc = s7_gc_protect(sc, st->out_port);
    s7_set_current_output_port(sc, st->out_port);
    st->err_port = s7_open_output_function(sc, s7_port_write);
    st->err_port_loc = s7_gc_protect(sc, st->err_port);
    s7_set_current_error_port(sc, st->err_port);

    /* thunks used by the safe evaluation entry points */
    st->eval_thunk = s7_make_function(sc, "qe--eval-thunk",
                                      g_thunk_eval, 0, 0, false, NULL);
    s7_gc_protect(sc, st->eval_thunk);
    st->eval_load_thunk = s7_make_function(sc, "qe--load-thunk",
                                           g_thunk_load, 0, 0, false, NULL);
    s7_gc_protect(sc, st->eval_load_thunk);
    st->eval_call_thunk = s7_make_function(sc, "qe--call-thunk",
                                           g_thunk_call, 0, 0, false, NULL);
    s7_gc_protect(sc, st->eval_call_thunk);
    st->err_handler = s7_make_function(sc, "qe--error-handler",
                                       g_error_handler, 2, 0, false, NULL);
    st->err_handler_loc = s7_gc_protect(sc, st->err_handler);

    s7_set_begin_hook(sc, qe_s7_begin_hook_cb);

    /* make the qemacs resource path visible to (load ...) */
    {
        char path[MAX_FILENAME_SIZE];
        const char *p, *q;
        pstrcpy(path, sizeof(path), qs->res_path);
        for (p = path; *p; p = q + (*q == ':')) {
            q = strchr(p, ':');
            if (!q)
                q = p + strlen(p);
            if (q > p) {
                char save = *(char *)q;
                *(char *)q = '\0';
                s7_add_to_load_path(sc, p);
                *(char *)q = save;
            }
            if (*q == '\0')
                break;
            q++;
        }
    }

    qe_s7_register_cmd_primitives(st);
    qe_s7_register_editor_primitives(st);
    qe_s7_register_hook_primitives(st);

    if (st->auto_load_core) {
        char filename[MAX_FILENAME_SIZE];
        if (qe_find_resource_file(qs, filename, sizeof(filename),
                                  "qe-core.scm") >= 0) {
            qe_s7_load_file(qs->active_window, filename, NULL);
        }
    }
    return 1;
}

static int g_s7_module_init(QEmacsState *qs)
{
    QES7State *st = qe_s7_state();

    if (strcmp(str_version, "QEmacs version " QE_VERSION) != 0) {
        qe_put_error(qs, "s7bridge: version mismatch (built for %s, running %s),"
                     " rebuild with make s7-plugin", QE_VERSION, str_version);
        return -1;
    }
    memset(st, 0, sizeof(*st));
    st->qs = qs;
    st->abi_magic = QE_S7_ABI_MAGIC;
    st->qe_state_size = sizeof(QEmacsState);
    st->edit_state_size = sizeof(EditState);
    st->eval_timeout_ms = 0;
    st->auto_load_core = 1;

    qe_register_commands(qs, NULL, s7_commands, countof(s7_commands));
    s7_variables[0].set_value = s7_set_timeout_var;
    s7_variables[1].set_value = s7_set_autoload_var;
    qe_register_variables(qs, s7_variables, countof(s7_variables));

    qe_s7_hooks_init(qs);
    qe_s7_repl_init(qs);
    return 0;
}

void qe_s7_shutdown(QEmacsState *qs)
{
    QES7State *st = qe_s7_state();

    if (!st->initialized)
        return;
    qe_s7_cmd_shutdown(st);
    qe_s7_prim_shutdown(st);
    qe_s7_hooks_shutdown(st);
    qe_s7_repl_shutdown(st);

    if (st->sc) {
        if (st->out_port_loc)
            s7_gc_unprotect_at(st->sc, st->out_port_loc);
        if (st->err_port_loc)
            s7_gc_unprotect_at(st->sc, st->err_port_loc);
        if (st->gc_table_loc)
            s7_gc_unprotect_at(st->sc, st->gc_table_loc);
        s7_free(st->sc);
        st->sc = NULL;
    }
    dbuf_free(&st->out_buf);
    dbuf_free(&st->err_buf);
    dbuf_free(&st->last_error);
    st->initialized = 0;
    st->qs = qs;
}

static void g_s7_module_exit(QEmacsState *qs)
{
    qe_s7_shutdown(qs);
}

qe_module_init(g_s7_module_init);
qe_module_exit(g_s7_module_exit);

#if defined(QE_MODULE) && defined(__GNUC__)
/* the dynamic loader does not call __qe_module_exit: provide a destructor */
__attribute__((destructor))
static void qe_s7_module_dtor(void)
{
    QES7State *st = qe_s7_state();
    if (st->initialized)
        qe_s7_shutdown(st->qs);
}
#endif
