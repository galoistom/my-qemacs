/*
 * QEmacs s7 Scheme bridge - L0 runtime
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * This file owns:
 *   - the module entry point and ABI guard (__qe_module_init)
 *   - lazy s7 initialisation, output port redirection and GC roots
 *   - zero patch error capture: every C -> Scheme evaluation goes through
 *     s7_call_with_catch(sc, s7_t(sc), thunk, handler); the handler reads
 *     (owlet) error-file/error-line, s7_format builds the message and
 *     s7_stacktrace the backtrace.  Everything is routed through
 *     qe_s7_report_error() into *errors* / *messages*: nothing is ever
 *     written to the process stdout/stderr.
 *   - C-g / SIGINT / timeout interruption (begin hook + primitive entry)
 *   - the s7-* interactive commands and --s7-load / --s7-eval
 *   - teardown (qe_module_exit + dlclose destructor)
 *
 * The ABI contract lives in plugins/s7/qe_s7_internal.h (frozen).
 *
 * Design notes
 * ------------
 *  * No patch to vendor/s7.c.  s7 only writes to the "current output port",
 *    which we replace by output-function ports feeding two DynBufs; those
 *    buffers are drained into *messages* (or into the REPL buffer).
 *  * s7_eval_c_string() reads only the FIRST form of its argument, so
 *    multi form snippets are wrapped in "(begin ...)" before evaluation.
 *    Line attribution for such snippets is the line of the first form
 *    (s7 can only do better when reading from a real file); file loading
 *    uses s7_load() which tracks file/line natively.
 *  * s7 11.9 may leave a stale (owlet) error-file string when an error
 *    crosses a nested evaluation, so the file/line known on the C side
 *    always wins over s7's error-file.
 */

#include <ctype.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef QE_MODULE
#include <dlfcn.h>
#endif

#include "qe_s7_internal.h"

/* Marker for the static build: a dynamically loaded s7bridge.so checks for
   this symbol and stays inert when s7 is already compiled into ./qe, so an
   installed ~/.qe/s7bridge.so never creates a second s7 interpreter. */
#ifndef QE_MODULE
const int qe_s7_builtin_marker = 1;
#endif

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
/* Private (non ABI) state owned by this file                  */

/* protected helper objects, created by qe_s7_ensure_init() */
static s7_pointer s7_write_thunk;
static s7_int s7_write_thunk_loc;
static s7_pointer s7_format_thunk;
static s7_int s7_format_thunk_loc;
static s7_pointer s7_quiet_handler;
static s7_int s7_quiet_handler_loc;
static s7_pointer s7_format_fn;         /* Scheme's (format ...) procedure */
static s7_int s7_format_fn_loc;

/* last error: filled by the C error handler, consumed by pop_eval() */
static char s7_err_file[MAX_FILENAME_SIZE];
static int s7_err_line;
static char s7_err_type[64];
static s7_pointer s7_err_info;
static int64_t s7_err_info_id;
static DynBuf s7_err_stack;     /* s7_stacktrace() of the last error */
static DynBuf s7_err_record;    /* "file:line: s7: message" */
static DynBuf s7_scratch;       /* value rendering scratch buffer */

/* current evaluation context, saved/restored around nested evaluations */
typedef enum {
    S7_EVAL_STRING,
    S7_EVAL_LOAD,
    S7_EVAL_CALL,
} S7EvalKind;

static const char *cur_eval_file;
static int cur_eval_line;
static S7EvalKind cur_eval_kind;

/* operands for the C thunks used by the safe evaluation entry points.
   s7 GC cannot see these statics: objects are held in the GC registry for
   the duration of the call. */
static const char *pending_code;
static const char *pending_file;
static s7_pointer pending_env;
static int64_t pending_env_id;
static s7_pointer pending_proc;
static s7_pointer pending_args;
static int64_t pending_proc_id;
static int64_t pending_args_id;
static s7_pointer pending_value;
static int64_t pending_value_id;
static int pending_value_readable;
static s7_pointer pending_fmt_info;
static int64_t pending_fmt_info_id;

/* SIGINT capture: installed only around the outermost evaluation */
static volatile sig_atomic_t s7_sigint_flag;
static struct sigaction s7_old_sigint;
static int s7_sigint_saved;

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

    if (!st->initialized || !st->gc_table || !obj)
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

    (void)sc;
    if (port == st->err_port)
        dbuf_putc(&st->err_buf, c);
    else
        dbuf_putc(&st->out_buf, c);
}

/***************************************************************/
/* Small helpers                                               */

/* Copy a region of the buffer into a fresh NUL terminated UTF-8 string. */
static char *s7_region_text(EditBuffer *b, int start, int stop, int *lenp)
{
    char *buf;
    int len;

    if (lenp)
        *lenp = 0;
    if (!b)
        return NULL;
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
        return NULL;
    len = eb_get_region_contents(b, start, stop, buf, len + 1, 0);
    if (len < 0)
        len = 0;
    buf[len] = '\0';
    if (lenp)
        *lenp = len;
    return buf;
}

/* 1-based line number of OFFSET in B. */
static int s7_buffer_line(EditBuffer *b, int offset)
{
    int line = 0, col = 0;

    eb_get_pos(b, &line, &col, offset);
    return line + 1;
}

static int s7_code_is_blank(const char *code)
{
    if (!code)
        return 1;
    while (*code) {
        if (!isspace((unsigned char)*code))
            return 0;
        code++;
    }
    return 1;
}

/* Make MESSAGE safe for a one line status/error record: control characters
   (including the '\007' / '\006' / '~' flags put_status interprets) become
   spaces, so the mandatory fixed "s7: " prefix is always the first text. */
static const char *s7_sanitize(const char *msg)
{
    static char buf[1024];
    int i;
    const char *p = (msg && *msg) ? msg : "error";

    for (i = 0; i < (int)sizeof(buf) - 1 && p[i]; i++) {
        unsigned char c = (unsigned char)p[i];
        buf[i] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
    }
    buf[i] = '\0';
    return buf;
}

/* Append an s7 string to a DynBuf.  s7 can hand out "empty" strings whose
   character pointer is NULL (seen for read errors), and the byte length is
   the only reliable way to copy binary safe strings. */
static void s7_dbuf_put_string(DynBuf *db, s7_pointer str)
{
    const char *p;
    s7_int len;

    if (!str || !s7_is_string(str))
        return;
    p = s7_string(str);
    len = s7_string_length(str);
    if (!p)
        return;
    if (len < 0)
        len = (s7_int)strlen(p);
    dbuf_put(db, (const uint8_t *)p, len);
}

/* Copy an s7 string into a C buffer, ignoring NULL / empty values. */
static void s7_copy_string(char *dst, size_t size, s7_pointer v)
{
    const char *src;

    if (!v || !s7_is_string(v) || size == 0)
        return;
    src = s7_string(v);
    if (!src || !*src)
        return;
    pstrcpy(dst, size, src);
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

/* resolve the edit state to report to, NULL only if no window exists */
static EditState *s7_report_window(EditState *s)
{
    QES7State *st = qe_s7_state();

    if (s && s->qs)
        return s;
    if (st->qs)
        return st->qs->active_window;
    return NULL;
}

s7_pointer qe_s7_raise(s7_scheme *sc, const char *type, const char *fmt, ...)
{
    char buf[MAX_SCREEN_WIDTH];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    /* the error handler formats this list, keep it in s7's own format */
    return s7_error(sc, s7_make_symbol(sc, type),
                    s7_list(sc, 1, s7_make_string(sc, buf)));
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
    s7_pointer res;
    char *buf;
    int len;

    buf = s7_region_text(b, start, stop, &len);
    if (!buf)
        return s7_make_string_with_length(sc, "", 0);
    res = s7_make_string_with_length(sc, buf, len);
    qe_free(&buf);
    return res;
}

/***************************************************************/
/* Output draining: captured stdout/stderr goes to *messages*  */

static void s7_drain_dbuf(EditBuffer *b, DynBuf *db)
{
    if (!b || db->size == 0)
        return;
    eb_write(b, b->total_size, db->buf, db->size);
    db->size = 0;
}

/* DynBuf are not NUL terminated: append a hidden NUL so the content can be
   used with "%s" (the visible size is unchanged). */
static const char *s7_dbuf_str(DynBuf *db)
{
    dbuf_putc(db, 0);
    if (!db->error)
        db->size--;
    return db->buf ? (const char *)db->buf : "";
}

void qe_s7_drain_output(EditState *s, EditBuffer *repl)
{
    QES7State *st = qe_s7_state();
    EditBuffer *target = repl;

    if (!st->initialized)
        return;
    if (!target) {
        s = s7_report_window(s);
        if (s && s->qs)
            target = qe_new_buffer(s->qs, "*messages*", BC_REUSE | BF_UTF8);
        else if (st->qs)
            target = qe_new_buffer(st->qs, "*messages*", BC_REUSE | BF_UTF8);
    }
    if (!target) {
        /* no buffer at all: drop the text, never fall back to the tty */
        st->out_buf.size = 0;
        st->err_buf.size = 0;
        return;
    }
    s7_drain_dbuf(target, &st->out_buf);
    s7_drain_dbuf(target, &st->err_buf);
}

/***************************************************************/
/* Error capture and reporting                                 */

/* Build the canonical record used for both *errors* and (qe--last-error):
   "file:line: s7: message". */
static void s7_record_error(const char *file, int line, const char *msg)
{
    s7_err_record.size = 0;
    if (file && *file)
        dbuf_printf(&s7_err_record, "%s:%d: ", file, line);
    else if (line > 0)
        dbuf_printf(&s7_err_record, "%d: ", line);
    dbuf_printf(&s7_err_record, "s7: %s", msg);
}

void qe_s7_report_error(EditState *s, const char *file, int line,
                        const char *func, const char *msg,
                        const char *stacktrace)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs;
    QErrorContext ec;
    const char *p = s7_sanitize(msg);
    EditBuffer *errb;

    (void)func;     /* kept for ABI compatibility; "s7: " is the prefix */
    s7_record_error(file, line, p);
    s = s7_report_window(s);
    qs = s ? s->qs : st->qs;
    if (s && qs) {
        /* put_error() prefixes the record with "file:line: " taken from
           qs->ec, then writes it to *errors* and *messages*.  ec.function is
           cleared so the record reads exactly "file:line: s7: ..." */
        ec = qs->ec;
        qs->ec.function = NULL;
        qs->ec.filename = (file && *file) ? file : NULL;
        qs->ec.lineno = line;
        put_error(s, "s7: %s", p);
        qs->ec = ec;
    } else if (qs) {
        /* no window (very early start up / late teardown): write straight
           into *errors*, never to the process tty */
        errb = qe_new_buffer(qs, "*errors*", BC_REUSE | BF_UTF8);
        if (errb)
            eb_printf(errb, "%s:%d: s7: %s\n",
                      file && *file ? file : "<s7>", line, p);
    }
    if (stacktrace && *stacktrace && qs) {
        errb = qe_new_buffer(qs, "*errors*", BC_REUSE | BF_UTF8);
        if (errb)
            eb_printf(errb, "%s", stacktrace);
    }
}

/* Read the location of the last error: first the error-file/error-line
   values, then the (owlet) environment where s7 really stores them. */
static void s7_capture_location(s7_scheme *sc)
{
    s7_pointer v, ow, e;

    s7_err_file[0] = '\0';
    s7_err_line = 0;

    v = s7_name_to_value(sc, "error-file");
    s7_copy_string(s7_err_file, sizeof(s7_err_file), v);
    v = s7_name_to_value(sc, "error-line");
    if (v && s7_is_integer(v))
        s7_err_line = (int)s7_integer(v);

    ow = s7_name_to_value(sc, "owlet");
    if (!ow)
        return;
    e = s7_call(sc, ow, s7_nil(sc));
    if (!e || !s7_is_let(e))
        return;
    v = s7_let_ref(sc, e, s7_make_symbol(sc, "error-file"));
    if (!s7_err_file[0])
        s7_copy_string(s7_err_file, sizeof(s7_err_file), v);
    v = s7_let_ref(sc, e, s7_make_symbol(sc, "error-line"));
    if (v && s7_is_integer(v) && s7_err_line <= 0)
        s7_err_line = (int)s7_integer(v);
}

/* Note: the const char * returned by s7_format() points into a string that
   is not GC protected, so it must never be handed to another s7 allocation.
   These thunks therefore call the Scheme (format ...) procedure and return
   the resulting string object, which the catch machinery keeps alive. */
static s7_pointer g_thunk_write(s7_scheme *sc, s7_pointer args)
{
    s7_pointer fl;

    (void)args;
    if (!s7_format_fn)
        return s7_f(sc);
    fl = s7_list(sc, 3, s7_f(sc),
                 s7_make_string(sc, pending_value_readable ? "~S" : "~A"),
                 pending_value);
    return s7_call(sc, s7_format_fn, fl);
}

/* thunk: (format #f . pending_fmt_info) */
static s7_pointer g_thunk_format(s7_scheme *sc, s7_pointer args)
{
    s7_pointer fl;

    (void)args;
    if (!s7_format_fn)
        return s7_f(sc);
    fl = s7_cons(sc, s7_f(sc), pending_fmt_info);
    return s7_call(sc, s7_format_fn, fl);
}

/* silently swallow an internal error (format/print failures) */
static s7_pointer g_quiet_handler(s7_scheme *sc, s7_pointer args)
{
    (void)args;
    return s7_f(sc);
}

/* Render VAL into OUT (readable = "~S" for status lines, display = "~A"
   for buffer insertion).  Errors inside s7's printer are caught here: they
   must never escape towards the tty. */
static void s7_write_value(s7_scheme *sc, s7_pointer val, DynBuf *out,
                           int readable)
{
    s7_pointer res;

    out->size = 0;
    if (!sc || !val)
        return;
    pending_value_readable = readable;
    pending_value = val;
    pending_value_id = qe_s7_gc_hold(sc, val);
    res = s7_call_with_catch(sc, s7_t(sc), s7_write_thunk, s7_quiet_handler);
    qe_s7_gc_release(sc, pending_value_id);
    pending_value = NULL;
    pending_value_id = 0;
    if (res && s7_is_string(res))
        s7_dbuf_put_string(out, res);
    else
        dbuf_putstr(out, "?");
}

/* Turn the captured (type info) into a readable message. */
static void s7_format_last_error(s7_scheme *sc)
{
    QES7State *st = qe_s7_state();
    s7_pointer info = s7_err_info, res;

    st->last_error.size = 0;
    if (info && s7_is_string(info)) {
        s7_dbuf_put_string(&st->last_error, info);
    } else if (info && s7_is_pair(info)) {
        pending_fmt_info = info;
        pending_fmt_info_id = qe_s7_gc_hold(sc, info);
        res = s7_call_with_catch(sc, s7_t(sc), s7_format_thunk,
                                 s7_quiet_handler);
        qe_s7_gc_release(sc, pending_fmt_info_id);
        pending_fmt_info = NULL;
        pending_fmt_info_id = 0;
        if (res && s7_is_string(res))
            s7_dbuf_put_string(&st->last_error, res);
    } else if (info && s7_is_symbol(info)) {
        dbuf_putstr(&st->last_error, s7_symbol_name(info));
    }
    if (st->last_error.size == 0) {
        if (s7_err_type[0])
            dbuf_putstr(&st->last_error, s7_err_type);
        else
            dbuf_putstr(&st->last_error, "s7 error");
    }
}

/* s7 error handler: called by s7_call_with_catch as (handler type info).
   It must not raise (an error inside the handler would escape the catch),
   so all allocation heavy work is deferred to s7_format_last_error().
   Returning #f makes s7_call_with_catch return #f. */
static s7_pointer g_error_handler(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    s7_pointer type = s7_car(args);
    s7_pointer info = s7_cadr(args);
    s7_pointer stp;

    st->last_eval_ok = 0;
    st->last_error.size = 0;
    s7_err_type[0] = '\0';
    if (s7_err_info_id) {
        qe_s7_gc_release(sc, s7_err_info_id);
        s7_err_info_id = 0;
    }
    s7_err_info = NULL;
    if (type && s7_is_symbol(type)) {
        const char *nm = s7_symbol_name(type);

        if (nm)
            pstrcpy(s7_err_type, sizeof(s7_err_type), nm);
    }
    s7_capture_location(sc);
    if (info && info != s7_undefined(sc)) {
        s7_err_info = info;
        s7_err_info_id = qe_s7_gc_hold(sc, info);
    }
    s7_err_stack.size = 0;
    stp = s7_stacktrace(sc);
    if (stp && s7_is_string(stp))
        s7_dbuf_put_string(&s7_err_stack, stp);
    return s7_f(sc);
}

static void s7_release_error_info(s7_scheme *sc)
{
    if (s7_err_info_id) {
        qe_s7_gc_release(sc, s7_err_info_id);
        s7_err_info_id = 0;
    }
    s7_err_info = NULL;
}

/***************************************************************/
/* Interrupt & timeout handling                                */
/*
 * Interruption is cooperative: the check runs from the s7 begin hook, from
 * every qe-* primitive entry and from the evaluation entry points.
 *
 * Known s7 11.9 boundary (measured): the begin hook is only called for
 * body blocks with three or more expressions, the optimizer compiles one and
 * two expression blocks to fast paths (OP_BEGIN_2_UNCHECKED / OP_DOX_*) that
 * skip it.  A loop like (do ((i 0 (+ i 1))) ((>= i N)) (begin i)) therefore
 * cannot be interrupted; adding a third expression, or calling any qe-*
 * primitive, gives the evaluator a chance to notice C-g / the timeout.
 *
 * Calling s7_quit() directly from the SIGALRM/SIGINT handler was tried and
 * rejected: it aborts the s7 stack in the middle of an eval step and crashes
 * roughly one run in three.  The signal handlers therefore only record a
 * flag which the next cooperative check consumes.
 */

/* Non blocking single byte read from the tty, only when the current display
   really is the tty driver.  Returns 1 when the byte was C-g. */
static int s7_tty_take_key(QEmacsState *qs)
{
    QEditScreen *screen;
    unsigned char c;
    int fd, n, flags;

    if (!qs || !(screen = qs->screen))
        return 0;
    /* the terminal display driver registers itself as "vt100" (tty.c),
       "tty" is accepted for forward compatibility */
    if (!screen->dpy.name
    ||  (!strequal(screen->dpy.name, "tty")
     &&  !strequal(screen->dpy.name, "vt100")))
        return 0;
    if (!screen->STDIN || !screen->dpy.dpy_is_user_input_pending)
        return 0;
    fd = fileno(screen->STDIN);
    if (fd < 0)
        return 0;
    if (!qe__is_user_input_pending())
        return 0;
    flags = fcntl(fd, F_GETFL);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    n = read(fd, &c, 1);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags);
    if (n != 1)
        return 0;
    if (c == 0x07) {            /* C-g */
        return 1;
    }
    /* not an interrupt request: give the byte back to the editor */
    qe_unget_key(qs, c);
    return 0;
}

/* Detect an interrupt request without unwinding s7.  Returns 1 if the
   current evaluation must stop.  Sets st->interrupted to 1 (C-g / SIGINT)
   or 2 (timeout). */
static int s7_poll_interrupt(s7_scheme *sc)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;
    int elapsed;

    (void)sc;
    if (!st->initialized)
        return 0;
    if (st->interrupted)
        return 1;

    if (s7_sigint_flag) {
        s7_sigint_flag = 0;
        st->interrupted = 1;
        return 1;
    }
    elapsed = now_ms() - st->eval_start_ms;
    if (st->eval_timeout_ms > 0 && elapsed > st->eval_timeout_ms) {
        st->interrupted = 2;
        return 1;
    }
    /* 150ms grace period: typeahead must not abort short evaluations, and
       the fast poll flag (set every 20ms by the SIGVTALRM timer) keeps the
       common case almost free */
    if (qs && elapsed > 150 && qe__fast_test_event_poll_flag) {
        qe__fast_test_event_poll_flag = 0;
        if (s7_tty_take_key(qs)) {
            st->interrupted = 1;
            return 1;
        }
    }
    return 0;
}

/* Public entry used by qe-* primitives: stop the running evaluation. */
int qe_s7_check_interrupt(s7_scheme *sc)
{
    if (!s7_poll_interrupt(sc))
        return 0;
    if (sc)
        s7_quit(sc);
    return 1;
}

/* s7_set_begin_hook() callback: s7 unwinds the block when *val is true (and
   calls s7_quit() itself), so we must not unwind here. */
static void qe_s7_begin_hook_cb(s7_scheme *sc, bool *val)
{
    if (s7_poll_interrupt(sc))
        *val = true;
}

void qe_s7_set_timeout(int ms)
{
    QES7State *st = qe_s7_state();

    st->eval_timeout_ms = ms;
    st->eval_start_ms = now_ms();
    st->interrupted = 0;
    s7_sigint_flag = 0;
}

static void s7_sigint_handler(int sig)
{
    (void)sig;
    s7_sigint_flag = 1;
}

/* A temporary SIGINT handler is installed around the outermost evaluation:
   the tty is in raw mode so C-g never raises SIGINT, but headless/batch use
   and external `kill -INT` must still be able to break out of a loop. */
static void s7_install_sigint(void)
{
    struct sigaction sa;

    if (s7_sigint_saved)
        return;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = s7_sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;            /* no SA_RESTART: interrupt blocking calls */
    if (sigaction(SIGINT, &sa, &s7_old_sigint) == 0)
        s7_sigint_saved = 1;
}

static void s7_restore_sigint(void)
{
    if (!s7_sigint_saved)
        return;
    sigaction(SIGINT, &s7_old_sigint, NULL);
    s7_sigint_saved = 0;
}

/***************************************************************/
/* Safe evaluation entry points                                */

/* thunk: evaluate pending_code (already wrapped in "(begin ...)") */
static s7_pointer g_thunk_eval(s7_scheme *sc, s7_pointer args)
{
    s7_pointer port, form, env, res;

    (void)args;
    env = pending_env;
    if (!env || !s7_is_let(env))
        env = s7_rootlet(sc);
    port = s7_open_input_string(sc, pending_code);
    if (!port)
        return s7_f(sc);
    form = s7_read(sc, port);
    if (!form || form == s7_eof_object(sc)) {
        s7_close_input_port(sc, port);
        return s7_f(sc);
    }
    res = s7_eval(sc, form, env);
    s7_close_input_port(sc, port);
    return res;
}

/* thunk: (load pending_file) */
static s7_pointer g_thunk_load(s7_scheme *sc, s7_pointer args)
{
    s7_pointer res;

    (void)args;
    res = s7_load(sc, pending_file);
    if (!res) {
        /* s7_load returns NULL instead of raising when the file is missing */
        return s7_error(sc, s7_make_symbol(sc, "io-error"),
                        s7_list(sc, 2,
                                s7_make_string(sc, "load: no such file ~S"),
                                s7_make_string(sc, pending_file)));
    }
    return res;
}

/* thunk: (pending_proc . pending_args) */
static s7_pointer g_thunk_call(s7_scheme *sc, s7_pointer args)
{
    (void)args;
    return s7_call(sc, pending_proc, pending_args);
}

static void push_eval(EditState *s)
{
    QES7State *st = qe_s7_state();

    if (st->eval_depth == 0)
        s7_install_sigint();
    st->eval_depth++;
    st->last_eval_ok = 1;
    st->last_error.size = 0;
    s7_err_file[0] = '\0';
    s7_err_line = 0;
    s7_err_stack.size = 0;
    qe_s7_set_timeout(st->eval_timeout_ms);
    qe_s7_drain_output(s, st->repl_buf);
}

/* Called right after a s7_call_with_catch.  Returns 1 on success. */
static int pop_eval(EditState *s, s7_pointer val, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    int ok = st->last_eval_ok;

    s = s7_report_window(s);
    if (st->interrupted) {
        ok = 0;
        if (s && st->eval_depth <= 1)
            put_status(s, "s7: %s", st->interrupted == 2
                       ? "evaluation timed out" : "evaluation interrupted");
    } else if (!ok) {
        const char *file = cur_eval_file;
        int line = cur_eval_line;

        s7_format_last_error(st->sc);
        /* our own context wins over s7's (possibly stale) error-file */
        if (!file || !*file)
            file = s7_err_file[0] ? s7_err_file : "<s7>";
        if (cur_eval_kind == S7_EVAL_LOAD && s7_err_line > 0)
            line = s7_err_line;
        else if (line <= 0)
            line = s7_err_line > 0 ? s7_err_line : 1;
        qe_s7_report_error(s, file, line, "s7-eval",
                           s7_dbuf_str(&st->last_error),
                           s7_err_stack.size ? s7_dbuf_str(&s7_err_stack) : NULL);
    }
    s7_release_error_info(st->sc);
    qe_s7_drain_output(s, st->repl_buf);
    st->eval_depth--;
    if (st->eval_depth == 0)
        s7_restore_sigint();
    if (out_val)
        *out_val = val ? val : s7_f(st->sc);
    return ok;
}

static int evaluate(EditState *s, s7_pointer thunk, const char *filename,
                    int lineno, S7EvalKind kind, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    const char *save_file = cur_eval_file;
    int save_line = cur_eval_line;
    S7EvalKind save_kind = cur_eval_kind;
    s7_pointer val;
    int ok, save_ok = st->last_eval_ok;

    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    if (st->eval_depth >= QE_S7_MAX_EVAL_DEPTH) {
        qe_s7_report_error(s, filename ? filename : "<s7>", lineno
                           > 0 ? lineno : 1, "s7-eval",
                           "max eval depth reached (nested evaluation)", NULL);
        if (out_val)
            *out_val = s7_f(st->sc);
        return 0;
    }
    cur_eval_file = filename;
    cur_eval_line = lineno;
    cur_eval_kind = kind;
    push_eval(s);
    val = s7_call_with_catch(st->sc, s7_t(st->sc), thunk, st->err_handler);
    ok = pop_eval(s, val, out_val);
    /* the enclosing evaluation level keeps its own status */
    st->last_eval_ok = save_ok;
    cur_eval_file = save_file;
    cur_eval_line = save_line;
    cur_eval_kind = save_kind;
    return ok;
}

int qe_s7_eval_string(EditState *s, const char *code, const char *filename,
                      int lineno, s7_pointer env, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    char *src;
    size_t len;
    int ok;

    if (!code)
        return 0;
    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    if (s7_code_is_blank(code)) {
        if (out_val)
            *out_val = s7_f(st->sc);
        return 1;
    }
    /* s7_eval_c_string only reads the first form: wrap the snippet */
    len = strlen(code);
    src = qe_malloc_array(char, len + 16);
    if (!src)
        return 0;
    snprintf(src, len + 16, "(begin %s\n)", code);
    pending_code = src;
    pending_env = (env && s7_is_let(env)) ? env : NULL;
    pending_env_id = pending_env ? qe_s7_gc_hold(st->sc, pending_env) : 0;
    ok = evaluate(s, st->eval_thunk, filename, lineno, S7_EVAL_STRING, out_val);
    if (pending_env_id)
        qe_s7_gc_release(st->sc, pending_env_id);
    pending_env = NULL;
    pending_env_id = 0;
    pending_code = NULL;
    qe_free(&src);
    return ok;
}

int qe_s7_load_file(EditState *s, const char *filename, s7_pointer env)
{
    QES7State *st = qe_s7_state();
    int ok;

    (void)env;
    if (!filename)
        return 0;
    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    pending_file = filename;
    ok = evaluate(s, st->eval_load_thunk, filename, 1, S7_EVAL_LOAD, NULL);
    pending_file = NULL;
    return ok;
}

int qe_s7_call_proc(EditState *s, s7_pointer proc, s7_pointer args,
                    const char *context, s7_pointer *out_val)
{
    QES7State *st = qe_s7_state();
    int ok;

    if (!proc)
        return 0;
    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return 0;
    pending_proc = proc;
    pending_args = args ? args : s7_nil(st->sc);
    pending_proc_id = qe_s7_gc_hold(st->sc, pending_proc);
    pending_args_id = qe_s7_gc_hold(st->sc, pending_args);
    ok = evaluate(s, st->eval_call_thunk, context ? context : "<s7-call>", 1,
                  S7_EVAL_CALL, out_val);
    qe_s7_gc_release(st->sc, pending_proc_id);
    qe_s7_gc_release(st->sc, pending_args_id);
    pending_proc_id = pending_args_id = 0;
    pending_proc = NULL;
    pending_args = NULL;
    return ok;
}

/***************************************************************/
/* Internal primitives (test/introspection helpers)            */

/* (qe--last-error): the last record routed to *errors*, or #f.
   INTERNAL: only for tests and the REPL, do not rely on it. */
static s7_pointer g_last_error(s7_scheme *sc, s7_pointer args)
{
    qe_s7_check_interrupt(sc);
    (void)args;
    if (s7_err_record.size == 0)
        return s7_f(sc);
    return s7_make_string_with_length(sc, (const char *)s7_err_record.buf,
                                      s7_err_record.size);
}

/* (qe--eval-string code): re-entrant evaluation.
   INTERNAL: exists so the QE_S7_MAX_EVAL_DEPTH guard can be exercised. */
static s7_pointer g_internal_eval_string(s7_scheme *sc, s7_pointer args)
{
    s7_pointer arg = s7_car(args);
    s7_pointer val = s7_f(sc);
    EditState *s;

    qe_s7_check_interrupt(sc);
    if (!s7_is_string(arg))
        return s7_wrong_type_arg_error(sc, "qe--eval-string", 1, arg,
                                       "a string");
    s = qe_s7_cur_window(sc);
    if (!qe_s7_eval_string(s, s7_string(arg), "<qe--eval-string>", 1, NULL,
                           &val))
        return s7_f(sc);
    return val;
}

static void s7_register_internal_primitives(s7_scheme *sc)
{
    s7_define_function(sc, "qe--last-error", g_last_error, 0, 0, false,
                       "(qe--last-error) INTERNAL: last record routed to "
                       "*errors* (file:line: s7: message), or #f");
    s7_define_function(sc, "qe--eval-string", g_internal_eval_string, 1, 0,
                       false,
                       "(qe--eval-string str) INTERNAL: re-entrant evaluation "
                       "used to test the evaluation depth guard");
}

/***************************************************************/
/* Last S-expression scanner (for s7-eval-last-sexp)           */

/* Skip one string literal starting at POS (which must be '"').
   Returns 1 and sets *ENDP on success, 0 when unterminated. */
static int s7_skip_string(EditBuffer *b, int pos, int limit, int *endp)
{
    int p = eb_next(b, pos), next;
    char32_t ch;

    while (p < limit) {
        ch = eb_nextc(b, p, &next);
        if (ch == '\\') {
            p = (next < limit) ? eb_next(b, next) : limit;
            continue;
        }
        if (ch == '"') {
            *endp = next;
            return 1;
        }
        p = next;
    }
    return 0;
}

static int s7_scan_datum(EditBuffer *b, int pos, int limit, int *endp);

/* Skip a line comment starting at POS (which must be ';'). */
static int s7_skip_line_comment(EditBuffer *b, int pos, int limit)
{
    int next;
    char32_t ch;

    while (pos < limit) {
        ch = eb_nextc(b, pos, &next);
        if (ch == '\n')
            return next;
        pos = next;
    }
    return pos;
}

/* Skip blanks, line comments, #| ... |# block comments and #; datums.
   Returns the offset of the next datum start (<= LIMIT). */
static int s7_skip_blank(EditBuffer *b, int pos, int limit)
{
    int next;
    char32_t ch;

    for (;;) {
        if (pos >= limit)
            return pos;
        ch = eb_nextc(b, pos, &next);
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'
        ||  ch == '\f' || ch == '\v') {
            pos = next;
            continue;
        }
        if (ch == ';') {
            pos = s7_skip_line_comment(b, pos, limit);
            continue;
        }
        if (ch == '#' && next < limit) {
            int n2;
            char32_t c2 = eb_nextc(b, next, &n2);

            if (c2 == '|') {            /* #| ... |# */
                int p = n2, depth = 1;

                while (p < limit && depth > 0) {
                    char32_t c = eb_nextc(b, p, &next);
                    if (c == '|' && next < limit
                    &&  eb_peekc(b, next) == '#') {
                        depth--;
                        p = eb_next(b, next);
                        continue;
                    }
                    if (c == '#' && next < limit
                    &&  eb_peekc(b, next) == '|') {
                        depth++;
                        p = eb_next(b, next);
                        continue;
                    }
                    p = next;
                }
                pos = p;
                continue;
            }
            if (c2 == ';') {            /* #; datum comment */
                int e, q = s7_skip_blank(b, n2, limit);

                if (!s7_scan_datum(b, q, limit, &e))
                    return limit;
                pos = e;
                continue;
            }
        }
        return pos;
    }
}

/* Scan one complete datum starting at POS.  Returns 1 and sets *ENDP, or 0
   if the datum is incomplete / not a datum start. */
static int s7_scan_datum(EditBuffer *b, int pos, int limit, int *endp)
{
    int p = pos, next = pos;
    char32_t ch;

    if (pos >= limit)
        return 0;
    ch = eb_nextc(b, p, &next);
    switch (ch) {
    case '(':
    case '[':
    case '{': {
        char32_t close = (ch == '(') ? ')' : (ch == '[') ? ']' : '}';
        int depth = 1;

        p = next;
        while (p < limit) {
            ch = eb_nextc(b, p, &next);
            if (ch == '"') {
                if (!s7_skip_string(b, p, limit, &p))
                    return 0;
                continue;
            }
            if (ch == ';') {
                p = s7_skip_line_comment(b, p, limit);
                continue;
            }
            if (ch == '(' || ch == '[' || ch == '{') {
                depth++;
            } else if (ch == ')' || ch == ']' || ch == '}') {
                depth--;
                if (depth == 0 && ch == close) {
                    *endp = next;
                    return 1;
                }
            }
            p = next;
        }
        return 0;
    }
    case ')':
    case ']':
    case '}':
        return 0;
    case '"':
        return s7_skip_string(b, pos, limit, endp);
    case '\'':
    case '`':
    case ',': {
        /* quote / quasiquote / unquote prefixes: the datum follows */
        int e, q = s7_skip_blank(b, next, limit);

        if (ch == ',' && q < limit && eb_peekc(b, q) == '@')
            q = s7_skip_blank(b, eb_next(b, q), limit);
        if (!s7_scan_datum(b, q, limit, &e))
            return 0;
        *endp = e;
        return 1;
    }
    case '#': {
        char32_t c2 = (next < limit) ? eb_peekc(b, next) : 0;

        if (c2 == '(' || c2 == '[') {       /* vector literal #( ... ) */
            char32_t close = (c2 == '(') ? ')' : ']';
            int depth = 1;

            p = eb_next(b, next);
            while (p < limit) {
                ch = eb_nextc(b, p, &next);
                if (ch == '"') {
                    if (!s7_skip_string(b, p, limit, &p))
                        return 0;
                    continue;
                }
                if (ch == ';') {
                    p = s7_skip_line_comment(b, p, limit);
                    continue;
                }
                if (ch == '(' || ch == '[' || ch == '{') {
                    depth++;
                } else if (ch == ')' || ch == ']' || ch == '}') {
                    depth--;
                    if (depth == 0 && ch == close) {
                        *endp = next;
                        return 1;
                    }
                }
                p = next;
            }
            return 0;
        }
        if (c2 == '\\') {           /* character literal: #\a  #\space */
            int q = eb_next(b, next), n2;
            char32_t c;

            if (q >= limit) {
                *endp = q;
                return 1;
            }
            c = eb_nextc(b, q, &n2);
            if (c == '(' || c == ')' || c == ' ' || c == '"' || c == ';') {
                *endp = n2;
                return 1;
            }
            while (q < limit) {
                c = eb_nextc(b, q, &n2);
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r'
                ||  c == '(' || c == ')' || c == '[' || c == ']'
                ||  c == '"' || c == ';')
                    break;
                q = n2;
            }
            *endp = q;
            return 1;
        }
        break;                      /* #t / #f / #x1f ... : plain atom */
    }
    default:
        break;
    }
    /* atom: consume up to a delimiter */
    p = pos;
    while (p < limit) {
        ch = eb_nextc(b, p, &next);
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'
        ||  ch == '\f' || ch == '\v' || ch == '(' || ch == ')'
        ||  ch == '[' || ch == ']' || ch == '{' || ch == '}'
        ||  ch == '"' || ch == ';')
            break;
        p = next;
    }
    if (p == pos)
        return 0;
    *endp = p;
    return 1;
}

/* Find the last complete datum that ends at or before LIMIT.
   The scan runs forward so strings, comments and nested lists are honored. */
static int s7_last_sexp_range(EditBuffer *b, int limit, int *startp,
                              int *endp)
{
    int pos = 0, start, end, best_start = -1, best_end = -1;

    if (!b || limit <= 0)
        return 0;
    if (limit > b->total_size)
        limit = b->total_size;
    for (;;) {
        pos = s7_skip_blank(b, pos, limit);
        if (pos >= limit)
            break;
        start = pos;
        if (!s7_scan_datum(b, start, limit, &end))
            break;
        if (end > limit)
            break;
        best_start = start;
        best_end = end;
        pos = end;
    }
    if (best_start < 0)
        return 0;
    *startp = best_start;
    *endp = best_end;
    return 1;
}

/***************************************************************/
/* Interactive commands                                        */

/* display the result of an evaluation on the status line */
static void s7_show_result(EditState *s, s7_pointer val)
{
    QES7State *st = qe_s7_state();

    if (!s)
        return;
    s7_write_value(st->sc, val, &s7_scratch, 1);
    put_status(s, "-> %s", s7_scratch.size ? s7_dbuf_str(&s7_scratch) : "?");
}

/* insert the result at point, replacing [start, stop) when requested */
static void s7_insert_result(EditState *s, s7_pointer val, int start, int stop)
{
    QES7State *st = qe_s7_state();
    EditBuffer *b = s->b;

    if (stop > start && check_read_only(s))
        return;
    s7_write_value(st->sc, val, &s7_scratch, 0);
    if (stop > start) {
        if (s->b != b || stop > b->total_size)
            return;             /* the evaluation changed the buffer: bail out */
        eb_delete_range(b, start, stop);
    }
    s->offset = start + eb_insert_utf8_buf(b, start,
                                           s7_scratch.size
                                           ? cs8(s7_scratch.buf) : "",
                                           s7_scratch.size);
}

static void do_s7_eval(EditState *s, const char *code, int argval)
{
    s7_pointer val = NULL;

    /* NO_ARG (no prefix) is INT_MIN: only a positive prefix inserts the
       result into the buffer, anything else reports it on the status line */
    if (argval > 0 && check_read_only(s))
        return;
    if (!qe_s7_eval_string(s, code, "<string>", 1, NULL, &val))
        return;
    if (argval > 0)
        s7_insert_result(s, val, s->offset, s->offset);
    else
        s7_show_result(s, val);
}

static void do_s7_load(EditState *s, const char *filename)
{
    /* errors are reported by qe_s7_load_file itself */
    qe_s7_load_file(s, filename, NULL);
}

/* Evaluate the text of [start, stop).  With a prefix argument the region is
   replaced by the result, otherwise the result goes to the status line. */
static void s7_eval_text(EditState *s, int start, int stop, int argval)
{
    EditBuffer *b = s->b;
    const char *fname;
    char *text;
    s7_pointer val = NULL;
    int line;
    int len = 0;

    if (start > stop) {
        int tmp = start;
        start = stop;
        stop = tmp;
    }
    if (start < 0)
        start = 0;
    if (stop > b->total_size)
        stop = b->total_size;
    fname = b->filename[0] ? b->filename
          : (b->name[0] ? b->name : "<buffer>");
    line = s7_buffer_line(b, start);
    text = s7_region_text(b, start, stop, &len);
    if (!text)
        return;
    if (!qe_s7_eval_string(s, text, fname, line, NULL, &val)) {
        qe_free(&text);
        return;
    }
    qe_free(&text);
    if (argval > 0) {
        /* prefix argument: replace the evaluated text with the result */
        s7_insert_result(s, val, start, stop);
    } else {
        s7_show_result(s, val);
    }
}

static void do_s7_eval_region(EditState *s, int argval)
{
    s->region_style = 0;
    s7_eval_text(s, s->b->mark, s->offset, argval);
}

static void do_s7_eval_buffer(EditState *s, int argval)
{
    s7_eval_text(s, 0, s->b->total_size, argval);
}

static void do_s7_eval_last_sexp(EditState *s, int argval)
{
    int start = 0, end = 0;

    if (!s7_last_sexp_range(s->b, s->offset, &start, &end)) {
        put_status(s, "s7: no S-expression before point");
        return;
    }
    s7_eval_text(s, start, end, argval);
}

static const CmdDef s7_commands[] = {
    CMD2("s7-eval", "",
         "Evaluate a Scheme expression",
         do_s7_eval, ESsi, "s{Expression: }[.symbol]|expression|P")
    CMD2("s7-load", "",
         "Load a Scheme file",
         do_s7_load, ESs, "s{File: }|file|")
    CMD2("s7-eval-region", "",
         "Evaluate the region as Scheme (prefix: replace it with the result)",
         do_s7_eval_region, ESi, "P")
    CMD2("s7-eval-buffer", "",
         "Evaluate the buffer as Scheme (prefix: replace it with the result)",
         do_s7_eval_buffer, ESi, "P")
    CMD2("s7-eval-last-sexp", "",
         "Evaluate the S-expression before point (prefix: insert the result)",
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

static VarDef s7_variables[] = {
    G_VAR_F("s7-eval-timeout-ms", s7_eval_timeout_ms, VAR_NUMBER, VAR_RW,
            s7_set_timeout_var,
            "s7 evaluation timeout in milliseconds (0 = no limit)")
    G_VAR_F("s7-auto-load-core", s7_auto_load_core, VAR_NUMBER, VAR_RW,
            s7_set_autoload_var,
            "load qe-core.scm when s7 is initialised (default 1)")
};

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
/* --s7-load / --s7-eval command line options                  */
/*
 * Both options are queued and executed immediately when a window already
 * exists, which is the case while qe_parse_command_line() runs: qe_init()
 * creates the *scratch* window and a null display driver *before* parsing
 * options, so put_status()/put_error() are safe at that point.  This is
 * deliberately not a bottom half: url_main_loop() is only reached after the
 * +load/+eval arguments, and a batch script that calls exit_qemacs() would
 * never run it.  A queue is kept so that early (no window) requests are
 * flushed later from qe_s7_ensure_init().
 */

typedef struct QES7CliRequest {
    struct QES7CliRequest *next;
    int eval;
    char *arg;
} QES7CliRequest;

static QES7CliRequest *s7_cli_first, *s7_cli_last;
static int s7_cli_running;

static void s7_cli_drain(QEmacsState *qs)
{
    QES7CliRequest *r;

    if (s7_cli_running)
        return;
    if (!qs || !qs->active_window)
        return;
    s7_cli_running = 1;
    while ((r = s7_cli_first) != NULL) {
        s7_cli_first = r->next;
        if (!s7_cli_first)
            s7_cli_last = NULL;
        if (r->eval)
            qe_s7_eval_string(qs->active_window, r->arg, "<--s7-eval>", 1,
                              NULL, NULL);
        else
            qe_s7_load_file(qs->active_window, r->arg, NULL);
        qe_free(&r->arg);
        qe_free(&r);
    }
    s7_cli_running = 0;
}

static void s7_cli_push(QEmacsState *qs, int eval, const char *arg)
{
    QES7CliRequest *r;

    if (!arg)
        return;
    r = qe_mallocz(QES7CliRequest);
    if (!r)
        return;
    r->eval = eval;
    r->arg = qe_strdup(arg);
    if (s7_cli_last)
        s7_cli_last->next = r;
    else
        s7_cli_first = r;
    s7_cli_last = r;
    s7_cli_drain(qs);
}

static void s7_cli_load_option(QEmacsState *qs, const char *arg)
{
    s7_cli_push(qs, 0, arg);
}

static void s7_cli_eval_option(QEmacsState *qs, const char *arg)
{
    s7_cli_push(qs, 1, arg);
}

static CmdLineOptionDef s7_cmd_options[] = {
    CMD_LINE_FARG("", "s7-load", "FILE", s7_cli_load_option,
                  "load a Scheme file at start up"),
    CMD_LINE_FARG("", "s7-eval", "EXPR", s7_cli_eval_option,
                  "evaluate a Scheme expression at start up"),
    CMD_LINE_LINK()
};

static void s7_cli_free(void)
{
    QES7CliRequest *r;

    while ((r = s7_cli_first) != NULL) {
        s7_cli_first = r->next;
        qe_free(&r->arg);
        qe_free(&r);
    }
    s7_cli_last = NULL;
}

/***************************************************************/
/* Initialization                                              */

/* make the qemacs resource path visible to (load ...), keeping the
   res_path priority order (s7_add_to_load_path conses) */
static void s7_setup_load_path(QEmacsState *qs, s7_scheme *sc)
{
    char path[MAX_FILENAME_SIZE];
    char *comp[32];
    int n = 0, i;
    char *p, *q;

    pstrcpy(path, sizeof(path), qs->res_path);
    for (p = path; p && *p && n < (int)countof(comp); ) {
        q = strchr(p, ':');
        if (q)
            *q = '\0';
        if (*p)
            comp[n++] = p;
        if (!q)
            break;
        p = q + 1;
    }
    for (i = n - 1; i >= 0; i--)
        s7_add_to_load_path(sc, comp[i]);
}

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
    if (st->sc)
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

    dbuf_init(&st->out_buf);
    dbuf_init(&st->err_buf);
    dbuf_init(&st->last_error);
    dbuf_init(&s7_err_stack);
    dbuf_init(&s7_err_record);
    dbuf_init(&s7_scratch);

    gc_table_init(sc);

    /* redirect stdout/stderr ports into memory buffers: no Scheme output
       may ever reach the process tty */
    st->out_port = s7_open_output_function(sc, s7_port_write);
    st->out_port_loc = s7_gc_protect(sc, st->out_port);
    s7_set_current_output_port(sc, st->out_port);
    st->err_port = s7_open_output_function(sc, s7_port_write);
    st->err_port_loc = s7_gc_protect(sc, st->err_port);
    s7_set_current_error_port(sc, st->err_port);

    /* thunks and helpers used by the safe evaluation entry points */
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
    s7_write_thunk = s7_make_function(sc, "qe--write-thunk",
                                      g_thunk_write, 0, 0, false, NULL);
    s7_write_thunk_loc = s7_gc_protect(sc, s7_write_thunk);
    s7_format_thunk = s7_make_function(sc, "qe--format-thunk",
                                       g_thunk_format, 0, 0, false, NULL);
    s7_format_thunk_loc = s7_gc_protect(sc, s7_format_thunk);
    s7_quiet_handler = s7_make_function(sc, "qe--quiet-handler",
                                        g_quiet_handler, 2, 0, false, NULL);
    s7_quiet_handler_loc = s7_gc_protect(sc, s7_quiet_handler);
    s7_format_fn = s7_name_to_value(sc, "format");
    if (s7_format_fn)
        s7_format_fn_loc = s7_gc_protect(sc, s7_format_fn);

    s7_set_begin_hook(sc, qe_s7_begin_hook_cb);

    st->eval_timeout_ms = s7_eval_timeout_ms;
    st->auto_load_core = s7_auto_load_core;
    st->initialized = 1;        /* from here on nested ensure_init() is a no-op */

    s7_setup_load_path(qs, sc);

    s7_register_internal_primitives(sc);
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
    /* flush --s7-load / --s7-eval requests queued before a window existed */
    s7_cli_drain(qs);
    return 1;
}

static int g_s7_module_init(QEmacsState *qs)
{
    QES7State *st = qe_s7_state();

#ifdef QE_MODULE
    /* This .so may be loaded by a ./qe that already has s7 built in
       (./configure --enable-s7): do nothing then.  RTLD_DEFAULT only sees
       the global scope, i.e. the main binary, not this shared object. */
    if (dlsym(RTLD_DEFAULT, "qe_s7_builtin_marker") != NULL)
        return 0;
#endif
    if (strcmp(str_version, "QEmacs version " QE_VERSION) != 0) {
        qe_put_error(qs, "s7bridge: version mismatch (built for %s, running "
                     "%s), rebuild with make s7-plugin",
                     QE_VERSION, str_version);
        return -1;
    }
    /* __qe_module_init runs before windows exist: never touch
       qs->active_window and never initialise s7 here */
    if (st->initialized)
        return 0;
    memset(st, 0, sizeof(*st));
    st->qs = qs;
    st->abi_magic = QE_S7_ABI_MAGIC;
    st->qe_state_size = sizeof(QEmacsState);
    st->edit_state_size = sizeof(EditState);
    st->eval_timeout_ms = s7_eval_timeout_ms;
    st->auto_load_core = s7_auto_load_core;

    qe_register_commands(qs, NULL, s7_commands, countof(s7_commands));
    qe_register_variables(qs, s7_variables, countof(s7_variables));
    qe_register_cmd_line_options(qs, s7_cmd_options);

    qe_s7_hooks_init(qs);
    qe_s7_repl_init(qs);
    return 0;
}

void qe_s7_shutdown(QEmacsState *qs)
{
    QES7State *st = qe_s7_state();

    s7_restore_sigint();
    s7_cli_free();
    if (st->initialized) {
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
            if (st->err_handler_loc)
                s7_gc_unprotect_at(st->sc, st->err_handler_loc);
            if (s7_write_thunk_loc)
                s7_gc_unprotect_at(st->sc, s7_write_thunk_loc);
            if (s7_format_thunk_loc)
                s7_gc_unprotect_at(st->sc, s7_format_thunk_loc);
            if (s7_quiet_handler_loc)
                s7_gc_unprotect_at(st->sc, s7_quiet_handler_loc);
            if (s7_format_fn_loc)
                s7_gc_unprotect_at(st->sc, s7_format_fn_loc);
            s7_free(st->sc);
            st->sc = NULL;
        }
        st->out_port_loc = st->err_port_loc = st->gc_table_loc = 0;
        st->err_handler_loc = 0;
        s7_write_thunk_loc = s7_format_thunk_loc = s7_quiet_handler_loc = 0;
        s7_format_fn_loc = 0;
        s7_format_fn = NULL;
        st->gc_table = NULL;
        st->err_handler = NULL;
        s7_write_thunk = s7_format_thunk = s7_quiet_handler = NULL;
        st->initialized = 0;
        st->eval_depth = 0;
        st->interrupted = 0;
    }
    dbuf_free(&st->out_buf);
    dbuf_free(&st->err_buf);
    dbuf_free(&st->last_error);
    dbuf_free(&s7_err_stack);
    dbuf_free(&s7_err_record);
    dbuf_free(&s7_scratch);
    st->qs = qs;
}

static void g_s7_module_exit(QEmacsState *qs)
{
    qe_s7_shutdown(qs);
}

qe_module_init(g_s7_module_init);
qe_module_exit(g_s7_module_exit);

#if defined(QE_MODULE) && defined(__GNUC__)
/* the dynamic loader does not call __qe_module_exit: provide a destructor so
   that ./qe --free-all and plain process exit both release s7 */
__attribute__((destructor))
static void qe_s7_module_dtor(void)
{
    QES7State *st = qe_s7_state();

    if (st->initialized)
        qe_s7_shutdown(st->qs);
}
#endif
