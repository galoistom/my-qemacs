/*
 * QEmacs s7 Scheme bridge - L2 editor primitives (Wave 1 / Agent C)
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * This file owns the ~50 core editor primitives exposed to Scheme:
 *
 *   position   qe-point qe-point-max qe-goto-char qe-mark qe-set-mark
 *              qe-line-number qe-column-number qe-bol qe-eol qe-goto-line
 *              qe-char-after
 *   text       qe-buffer-string qe-insert qe-delete-region qe-replace-string
 *              qe-search-forward qe-re-search-forward
 *   buffer     qe-buffer-name qe-buffer-file-name qe-buffer-modified?
 *              qe-read-only? qe-buffer-list qe-switch-buffer
 *              qe-get-buffer-create qe-kill-buffer qe-find-file
 *              qe-save-buffer qe-write-file qe-with-buffer
 *   mode/ui    qe-mode qe-set-mode qe-get-var qe-set-var qe-set-style
 *              qe-define-color qe-message qe-report-error qe-redraw
 *   async      qe-add-timer qe-cancel-timer qe-read-string qe-shell-command
 *              qe-yank-text
 *
 * Rules that every primitive below follows (see notes/s7-scheme-plan.md):
 *   - call qe_s7_check_interrupt() at entry and inside long C loops, because
 *     the s7 begin hook only fires for multi-expression blocks;
 *   - writing primitives go through qe_s7_require_writable(), which raises a
 *     catchable 'read-only-buffer error instead of silently doing nothing;
 *   - after any C call that may delete windows or buffers, revalidate the
 *     window with qe_check_window() / the buffer with qe_check_buffer();
 *   - window offsets are byte offsets into the buffer; text crossing the
 *     C/Scheme boundary is always UTF-8 and binary safe (NUL bytes kept);
 *   - no s7_format() result is ever handed to another allocating s7 call,
 *     messages are built in local char buffers.
 */

#include "qe_s7_internal.h"
#include "libregexp.h"

/***************************************************************/
/* Generic helpers                                             */

/* Set while the primitives are registered and s7 is alive: asynchronous
 * callbacks (timers, minibuffer) must not touch s7 after qe_s7_shutdown(). */
static int prim_alive;

/* Cooperative interruption.  Called at the entry of every primitive and
 * inside the scan loops; raises a catchable 'interrupted error so that the
 * whole evaluation unwinds instead of continuing with a half-valid state. */
static void prim_check(s7_scheme *sc)
{
    if (qe_s7_check_interrupt(sc)) {
        s7_error(sc, s7_make_symbol(sc, "interrupted"),
                 s7_list(sc, 1, s7_make_string(sc, "evaluation interrupted")));
    }
}

static s7_int prim_int(s7_scheme *sc, s7_pointer arg, const char *caller)
{
    if (!s7_is_integer(arg)) {
        qe_s7_raise(sc, "wrong-type-arg", "%s: integer expected", caller);
        return 0;
    }
    return s7_integer(arg);
}

/* Returns the C string of a Scheme string.  For binary safe data use
 * prim_blob() instead (s7 strings may contain NUL bytes). */
static const char *prim_str(s7_scheme *sc, s7_pointer arg, const char *caller)
{
    if (!s7_is_string(arg)) {
        qe_s7_raise(sc, "wrong-type-arg", "%s: string expected", caller);
        return "";
    }
    return s7_string(arg);
}

/* Byte length of a Scheme string, plus its data pointer. */
static const char *prim_blob(s7_scheme *sc, s7_pointer arg, s7_int *lenp,
                             const char *caller)
{
    if (!s7_is_string(arg)) {
        qe_s7_raise(sc, "wrong-type-arg", "%s: string expected", caller);
        *lenp = 0;
        return "";
    }
    *lenp = s7_string_length(arg);
    return s7_string(arg);
}

/* Return the IDX'th argument of ARGS when it was actually supplied and is
 * not #f, else NULL.  Optional arguments cannot be tested with s7_cadr():
 * when the call has fewer arguments than the argument list, s7_car() of the
 * empty list returns an internal sentinel that is not s7_nil(sc), so the
 * argument list is walked instead. */
static s7_pointer prim_opt(s7_scheme *sc, s7_pointer args, int idx)
{
    s7_pointer p;
    int i;

    for (i = 0, p = args; i < idx && s7_is_pair(p); i++)
        p = s7_cdr(p);
    if (!s7_is_pair(p))
        return NULL;
    p = s7_car(p);
    if (p == s7_f(sc) || p == s7_undefined(sc))
        return NULL;
    return p;
}

static bool prim_opt_bool(s7_scheme *sc, s7_pointer args, int idx)
{
    s7_pointer p = prim_opt(sc, args, idx);

    return p && s7_boolean(sc, p);
}

static int prim_clamp(EditBuffer *b, s7_int v)
{
    if (v <= 0)
        return 0;
    if (v >= b->total_size)
        return b->total_size;
    return (int)v;
}

/* optional position argument: defaults to point, always clamped */
static int prim_pos(s7_scheme *sc, s7_pointer args, int idx, EditState *s,
                    const char *caller)
{
    s7_pointer p = prim_opt(sc, args, idx);

    if (!p)
        return s->offset;
    return prim_clamp(s->b, prim_int(sc, p, caller));
}

/* Optional window argument handling: every primitive follows the same
 * entry sequence. */
static EditState *prim_window(s7_scheme *sc, const char *caller)
{
    prim_check(sc);
    return qe_s7_require_window(sc, caller);
}

static EditState *prim_writable(s7_scheme *sc, const char *caller)
{
    prim_check(sc);
    return qe_s7_require_writable(sc, caller);
}

/* Protected list building: intermediate pairs are kept alive across the
 * s7_cons() allocations that can trigger a GC. */
typedef struct PrimList {
    s7_pointer head;
    s7_int loc;
} PrimList;

static void prim_list_init(s7_scheme *sc, PrimList *pl)
{
    pl->head = s7_nil(sc);
    pl->loc = s7_gc_protect(sc, pl->head);
}

static void prim_list_push(s7_scheme *sc, PrimList *pl, s7_pointer elem)
{
    pl->head = s7_cons(sc, elem, pl->head);
    if (pl->loc)
        s7_gc_protect_via_location(sc, pl->head, pl->loc);
}

static s7_pointer prim_list_done(s7_scheme *sc, PrimList *pl)
{
    s7_pointer res = pl->head;

    if (pl->loc)
        s7_gc_unprotect_at(sc, pl->loc);
    pl->loc = 0;
    return res;
}

/***************************************************************/
/* Error protected Scheme calls                                */

/* (lambda (proc args) (catch #t (lambda () (apply proc args))
 *                            (lambda (type info) (list 'qe--error type info))))
 * built by qe_s7_register_editor_primitives(). */
static s7_pointer prim_catch_proc;
static s7_int prim_catch_loc;
/* the 'qe--error datum used by prim_catch_proc, interned once so that the
 * comparison below cannot allocate (and collect the result) */
static s7_pointer prim_error_sym;
static s7_int prim_error_sym_loc;

/* Call PROC with ARGS, converting a Scheme error into a failed call.
 *
 * A Scheme level catch is required here, not just the C level
 * s7_call_with_catch() of qe_s7_call_proc(): when an error is signalled
 * inside a callback that was itself called from a running s7 evaluation,
 * error_nr() looks for a catcher on the s7 op stack and then longjmps to
 * that catcher's C stack.  Every intermediate C frame re-throws Error_Jump
 * (see restore_jump_info()), so a plain C catch would be jumped over and
 * this C frame would never regain control: no GC release, no window
 * restore.  A Scheme catch turns the error into a Catch_Jump that runs the
 * handler and resumes the eval of our own s7_call_with_catch() frame. */
static int prim_protected_call(EditState *s, s7_pointer proc, s7_pointer args,
                               const char *context, s7_pointer *valp)
{
    QES7State *st = qe_s7_state();
    s7_scheme *sc = st->sc;
    s7_pointer wrapper, call_args, res = s7_f(sc);
    int ok;

    if (!sc || !prim_catch_proc) {
        /* not registered yet: fall back to the plain call */
        return qe_s7_call_proc(s, proc, args, context, valp);
    }
    wrapper = s7_gc_protected_at(sc, prim_catch_loc);
    if (!s7_is_procedure(wrapper))
        return qe_s7_call_proc(s, proc, args, context, valp);
    call_args = s7_list(sc, 2, proc, args);
    ok = qe_s7_call_proc(s, wrapper, call_args, context, &res);
    if (!ok) {
        /* interrupted or eval depth exceeded: already reported */
        if (valp)
            *valp = s7_f(sc);
        return 0;
    }
    if (s7_is_pair(res) && s7_car(res) == prim_error_sym) {
        char msg[MAX_SCREEN_WIDTH];
        s7_int loc = s7_gc_protect(sc, res);
        s7_pointer str = s7_object_to_string(sc, s7_caddr(res), false);

        snprintf(msg, sizeof(msg), "%s",
                 s7_is_string(str) ? s7_string(str) : "error in callback");
        s7_gc_unprotect_at(sc, loc);
        qe_s7_report_error(s, s ? (s->b->filename[0] ? s->b->filename
                                                     : s->b->name) : NULL,
                           0, context, msg, NULL);
        if (valp)
            *valp = s7_f(sc);
        return 0;
    }
    if (valp)
        *valp = res;
    return 1;
}

/***************************************************************/
/* Position primitives                                         */

static s7_pointer g_qe_point(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-point");

    (void)args;
    return s7_make_integer(sc, s->offset);
}

static s7_pointer g_qe_point_max(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-point-max");

    (void)args;
    return s7_make_integer(sc, s->b->total_size);
}

static s7_pointer g_qe_goto_char(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-goto-char");

    s->offset = prim_clamp(s->b, prim_int(sc, s7_car(args), "qe-goto-char"));
    return s7_make_integer(sc, s->offset);
}

static s7_pointer g_qe_mark(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-mark");

    (void)args;
    return s7_make_integer(sc, s->b->mark);
}

static s7_pointer g_qe_set_mark(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-set-mark");

    s->b->mark = prim_pos(sc, args, 0, s, "qe-set-mark");
    return s7_make_integer(sc, s->b->mark);
}

static s7_pointer g_qe_line_number(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-line-number");
    int line, col;

    eb_get_pos(s->b, &line, &col, prim_pos(sc, args, 0, s, "qe-line-number"));
    return s7_make_integer(sc, line + 1);      /* 1-based for the user */
}

static s7_pointer g_qe_column_number(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-column-number");
    int line, col;

    eb_get_pos(s->b, &line, &col, prim_pos(sc, args, 0, s, "qe-column-number"));
    return s7_make_integer(sc, col);           /* 0-based for the user */
}

static s7_pointer g_qe_bol(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-bol");

    return s7_make_integer(sc,
        eb_goto_bol(s->b, prim_pos(sc, args, 0, s, "qe-bol")));
}

static s7_pointer g_qe_eol(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-eol");

    return s7_make_integer(sc,
        eb_goto_eol(s->b, prim_pos(sc, args, 0, s, "qe-eol")));
}

static s7_pointer g_qe_goto_line(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-goto-line");
    int line, col = 0;

    line = (int)prim_int(sc, s7_car(args), "qe-goto-line");
    {
        s7_pointer p = prim_opt(sc, args, 1);

        if (p)
            col = (int)prim_int(sc, p, "qe-goto-line");
    }
    if (line < 1)
        line = 1;
    if (col < 0)
        col = 0;
    s->offset = eb_goto_pos(s->b, line - 1, col);
    return s7_make_integer(sc, s->offset);
}

static s7_pointer g_qe_char_after(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-char-after");
    int pos = prim_pos(sc, args, 0, s, "qe-char-after");

    if (pos >= s->b->total_size)
        return s7_f(sc);                       /* eof */
    return s7_make_integer(sc, eb_nextc(s->b, pos, &pos));
}

/***************************************************************/
/* Text primitives                                             */

static s7_pointer g_qe_buffer_string(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-buffer-string");
    EditBuffer *b = s->b;
    int start = 0, stop;

    stop = b->total_size;
    {
        s7_pointer p = prim_opt(sc, args, 0);

        if (p)
            start = prim_clamp(b, prim_int(sc, p, "qe-buffer-string"));
    }
    {
        s7_pointer p = prim_opt(sc, args, 1);

        if (p)
            stop = prim_clamp(b, prim_int(sc, p, "qe-buffer-string"));
    }
    /* qe_s7_region_string() calls eb_get_region_content_size() first, then
     * eb_get_region_contents() and s7_make_string_with_length(), so charset
     * and CRLF conversion never truncate or overflow. */
    return qe_s7_region_string(sc, b, start, stop);
}

static s7_pointer g_qe_insert(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_writable(sc, "qe-insert");
    s7_pointer p;
    int size = 0;

    for (p = args; s7_is_pair(p); p = s7_cdr(p)) {
        s7_int len;
        const char *buf = prim_blob(sc, s7_car(p), &len, "qe-insert");

        if (len <= 0)
            continue;
        size += eb_insert_utf8_buf(s->b, s->offset + size, buf, (int)len);
    }
    s->offset += size;
    return s7_make_integer(sc, s->offset);
}

static s7_pointer g_qe_delete_region(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_writable(sc, "qe-delete-region");
    EditBuffer *b = s->b;
    int start, stop, nb;

    start = prim_clamp(b, prim_int(sc, s7_car(args), "qe-delete-region"));
    stop = prim_clamp(b, prim_int(sc, s7_cadr(args), "qe-delete-region"));
    if (start > stop) {
        int tmp = start;
        start = stop;
        stop = tmp;
    }
    if (stop <= start)
        return s7_make_integer(sc, 0);
    nb = eb_delete_range(b, start, stop);
    /* keep point consistent: after the deletion every offset above the
     * deleted range is shifted down */
    if (s->offset >= stop)
        s->offset -= (stop - start);
    else if (s->offset > start)
        s->offset = start;
    return s7_make_integer(sc, nb >= 0 ? nb : stop - start);
}

static s7_pointer g_qe_replace_string(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_writable(sc, "qe-replace-string");
    QEmacsState *qs = s->qs;
    const char *from, *to;
    bool delimited;

    from = prim_str(sc, s7_car(args), "qe-replace-string");
    to = prim_str(sc, s7_cadr(args), "qe-replace-string");
    delimited = prim_opt_bool(sc, args, 2);
    if (*from == '\0')
        return s7_f(sc);
    /* do_replace_string() is the non interactive variant (noask = 1): it
     * never waits for keyboard input, unlike do_query_replace().  Its
     * DELIMITED argument is argval: 1 means "no word boundary". */
    do_replace_string(s, from, to, delimited ? 0 : 1);
    if (!qe_check_window(qs, &s))
        return s7_f(sc);
    return s7_t(sc);
}

static s7_pointer g_qe_search_forward(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-search-forward");
    EditBuffer *b = s->b;
    const char *needle;
    int bound, offset, found = 0, found_end = 0;
    bool no_move = false, hit = false;
    int count = 0;

    needle = prim_str(sc, s7_car(args), "qe-search-forward");
    bound = b->total_size;
    {
        s7_pointer p = prim_opt(sc, args, 1);

        if (p)
            bound = prim_clamp(b, prim_int(sc, p, "qe-search-forward"));
    }
    no_move = prim_opt_bool(sc, args, 2);
    if (*needle == '\0' || s->offset >= bound)
        return s7_f(sc);

    for (offset = s->offset; offset < bound; offset = eb_next(b, offset)) {
        int end = offset;

        if (eb_match_str_utf8(b, offset, needle, &end)) {
            found = offset;
            found_end = end > bound ? bound : end;
            hit = true;
            break;
        }
        /* the begin hook only fires for multi expression blocks: check the
         * interrupt flag from the scan loop as well */
        if (((++count) & 0x3ff) == 0)
            prim_check(sc);
    }
    if (!hit)
        return s7_f(sc);
    if (!no_move)
        s->offset = found_end;
    {
        PrimList pl;

        prim_list_init(sc, &pl);
        prim_list_push(sc, &pl, s7_make_integer(sc, found_end));
        prim_list_push(sc, &pl, s7_make_integer(sc, found));
        return prim_list_done(sc, &pl);
    }
}

static s7_pointer g_qe_re_search_forward(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-re-search-forward");
    EditBuffer *b = s->b;
    const char *pattern;
    s7_int pattern_len;
    int bound, offset, next, junk;
    int re_flags = LRE_FLAG_MULTILINE;
    char error_msg[128];
    uint8_t *regexp_bytes;
    uint8_t **capture;
    int regexp_len, capture_num, found, match_start = 0, match_end = 0;
    int i, count = 0;
    s7_pointer res = s7_f(sc);

    pattern = prim_blob(sc, s7_car(args), &pattern_len, "qe-re-search-forward");
    bound = b->total_size;
    {
        s7_pointer p = prim_opt(sc, args, 1);

        if (p)
            bound = prim_clamp(b, prim_int(sc, p, "qe-re-search-forward"));
    }
    {
        s7_pointer f = prim_opt(sc, args, 2);

        if (f && s7_is_integer(f)) {
            re_flags |= (int)s7_integer(f);
        } else if (f && s7_is_string(f)) {
            const char *p;

            for (p = s7_string(f); *p; p++) {
                switch (*p) {
                case 'i': re_flags |= LRE_FLAG_IGNORECASE; break;
                case 'm': re_flags |= LRE_FLAG_MULTILINE; break;
                case 's': re_flags |= LRE_FLAG_DOTALL; break;
                case 'g': case ' ': break;
                default:
                    return qe_s7_raise(sc, "invalid-regexp",
                                       "qe-re-search-forward: unknown flag"
                                       " '%c' (use i, m or s)", *p);
                }
            }
        } else if (f) {
            return qe_s7_raise(sc, "wrong-type-arg",
                               "qe-re-search-forward: flags must be a string"
                               " or an integer");
        }
    }
    if (bound < s->offset)
        bound = s->offset;

    /* Compile the pattern.  QEmacs' libregexp works on the EditBuffer
     * itself: the internal GET_CHAR macros run eb_nextc()/eb_prevc() so
     * multi-byte characters are matched as single characters and every
     * capture offset is a buffer byte offset, exactly as in search.c.
     * This is why no UTF-8 copy of the text needs to be extracted (and it
     * would not be possible for non UTF-8 buffers anyway). */
    regexp_bytes = lre_compile(&regexp_len, error_msg, sizeof(error_msg),
                               pattern, (size_t)pattern_len, re_flags, NULL);
    if (!regexp_bytes) {
        return qe_s7_raise(sc, "invalid-regexp",
                           "qe-re-search-forward: %s",
                           *error_msg ? error_msg : "invalid regular expression");
    }
    capture_num = lre_get_capture_count(regexp_bytes);
    if (capture_num <= 0)
        capture_num = 1;
    capture = qe_mallocz_array(uint8_t *, 2 * capture_num);
    if (!capture) {
        qe_free(&regexp_bytes);
        return qe_s7_raise(sc, "out-of-memory",
                           "qe-re-search-forward: cannot allocate captures");
    }

    for (offset = s->offset; offset <= bound; ) {
        int bof_char, eof_char;

        next = offset;
        bof_char = eb_prevc(b, offset, &junk);
        eof_char = eb_nextc(b, bound, &junk);
        found = lre_exec(capture, regexp_bytes, (const uint8_t *)(void *)b,
                         offset, bound, 0, NULL, bof_char, eof_char,
                         (unsigned int (*)(const uint8_t *, int, int *))
                         eb_nextc,
                         (unsigned int (*)(const uint8_t *, int, int *))
                         eb_prevc);
        if (found < 0)
            break;
        if (found > 0) {
            match_start = (int)(capture[0] - (uint8_t *)(void *)b);
            match_end = (int)(capture[1] - (uint8_t *)(void *)b);
            break;
        }
        if (offset >= bound)
            break;
        eb_nextc(b, offset, &next);          /* advance one character */
        if (((++count) & 0x3ff) == 0)
            prim_check(sc);
        offset = next;
    }
    if (found > 0) {
        PrimList pl;

        prim_list_init(sc, &pl);
        /* groups come last so that the list is built back to front */
        for (i = capture_num - 1; i >= 1; i--) {
            s7_pointer pair;

            if (!capture[2 * i] || !capture[2 * i + 1]) {
                pair = s7_f(sc);             /* group did not participate */
            } else {
                int gs = (int)(capture[2 * i] - (uint8_t *)(void *)b);
                int ge = (int)(capture[2 * i + 1] - (uint8_t *)(void *)b);

                pair = s7_cons(sc, s7_make_integer(sc, gs),
                               s7_make_integer(sc, ge));
            }
            prim_list_push(sc, &pl, pair);
        }
        prim_list_push(sc, &pl, s7_make_integer(sc, match_end));
        prim_list_push(sc, &pl, s7_make_integer(sc, match_start));
        res = prim_list_done(sc, &pl);
        /* point moves to the end of the match, like search-forward.  An
         * empty match still advances one character so that a naive
         * (while (qe-re-search-forward ...)) loop terminates. */
        if (match_end > match_start || match_end >= b->total_size) {
            s->offset = match_end;
        } else {
            int n = match_end;

            eb_nextc(b, match_end, &n);
            s->offset = n;
        }
    }
    qe_free(&capture);
    qe_free(&regexp_bytes);
    return res;
}

/***************************************************************/
/* Buffer primitives                                           */

static s7_pointer g_qe_buffer_name(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-buffer-name");

    (void)args;
    return s7_make_string(sc, s->b->name);
}

static s7_pointer g_qe_buffer_file_name(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-buffer-file-name");

    (void)args;
    if (!*s->b->filename)
        return s7_f(sc);
    return s7_make_string(sc, s->b->filename);
}

static s7_pointer g_qe_buffer_modified_p(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-buffer-modified?");

    (void)args;
    return s7_make_boolean(sc, s->b->modified != 0);
}

static s7_pointer g_qe_read_only_p(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-read-only?");

    (void)args;
    return s7_make_boolean(sc, (s->b->flags & BF_READONLY) != 0);
}

static s7_pointer g_qe_buffer_list(s7_scheme *sc, s7_pointer args)
{
    QEmacsState *qs;
    EditBuffer *b;
    bool include_sys = false;
    PrimList pl;

    (void)prim_window(sc, "qe-buffer-list");
    qs = qe_s7_state()->qs;
    include_sys = prim_opt_bool(sc, args, 0);
    prim_list_init(sc, &pl);
    for (b = qs->first_buffer; b; b = b->next) {
        if (!include_sys && (b->flags & BF_SYSTEM))
            continue;
        prim_list_push(sc, &pl, s7_make_string(sc, b->name));
    }
    return prim_list_done(sc, &pl);
}

static s7_pointer g_qe_switch_buffer(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-switch-buffer");
    QEmacsState *qs = s->qs;
    const char *name;
    EditBuffer *b;

    name = prim_str(sc, s7_car(args), "qe-switch-buffer");
    b = qe_find_buffer_name(qs, name);
    if (!b)
        return s7_f(sc);
    switch_to_buffer(s, b);
    if (!qe_check_window(qs, &s))
        return s7_f(sc);
    return s7_t(sc);
}

static s7_pointer g_qe_get_buffer_create(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-get-buffer-create");
    const char *name;
    EditBuffer *b;

    name = prim_str(sc, s7_car(args), "qe-get-buffer-create");
    b = qe_new_buffer(s->qs, name, BC_REUSE | BF_SAVELOG | BF_UTF8);
    if (!b)
        return s7_f(sc);
    return s7_make_string(sc, b->name);
}

static s7_pointer g_qe_kill_buffer(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-kill-buffer");
    QEmacsState *qs = s->qs;
    const char *name;
    EditBuffer *b;
    bool force = false;

    name = s->b->name;
    if (prim_opt(sc, args, 0))
        name = prim_str(sc, s7_car(args), "qe-kill-buffer");
    force = prim_opt_bool(sc, args, 1);
    b = qe_find_buffer_name(qs, name);
    if (!b)
        return s7_f(sc);
    /* never leave data behind silently and never pop a confirmation
     * minibuffer from a script: a modified file buffer needs force */
    if (!force && b->modified && b->filename[0] != '\0')
        return qe_s7_raise(sc, "buffer-modified",
                           "qe-kill-buffer: buffer '%s' is modified, pass"
                           " #t as FORCE", name);
    qe_kill_buffer(qs, b);
    qe_check_window(qs, &s);
    return s7_t(sc);
}

static s7_pointer g_qe_find_file(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-find-file");
    QEmacsState *qs = s->qs;
    const char *name;
    char filename[MAX_FILENAME_SIZE];

    name = prim_str(sc, s7_car(args), "qe-find-file");
    /* Unlike the interactive find-file command, a relative PATH is
     * resolved against the process working directory (like +load and
     * qe-write-file), not against the directory of the current buffer. */
    canonicalize_absolute_path(NULL, filename, sizeof(filename), name);
    qe_load_file(s, filename, LF_CWD_RELATIVE, 0);
    qe_check_window(qs, &s);
    return qe_find_buffer_filename(qs, filename) ? s7_t(sc) : s7_f(sc);
}

static s7_pointer g_qe_save_buffer(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-save-buffer");
    QEmacsState *qs = s->qs;
    EditBuffer *b;
    int nb;

    (void)args;
    b = s->b;
    if (!*b->filename)
        return qe_s7_raise(sc, "no-file-name",
                           "qe-save-buffer: buffer '%s' is not visiting a"
                           " file, use qe-write-file", b->name);
    if (qe_check_buffer_file(b, CBF_SAVE) == CBF_PROMPT)
        return qe_s7_raise(sc, "file-changed",
                           "qe-save-buffer: '%s' changed on disk, not"
                           " overwriting it", b->filename);
    /* run the same hooks as the interactive save-buffer command so that
       Scheme code and keyboard users see identical behaviour */
    qe_run_hooks(s, QE_HOOK_BEFORE_SAVE);
    if (!qe_check_window(qs, &s) || !qe_check_buffer(qs, &b))
        return s7_f(sc);
    nb = eb_save_buffer(b);
    if (nb >= 0 && qe_check_window(qs, &s))
        qe_run_hooks(s, QE_HOOK_AFTER_SAVE);
    return nb < 0 ? s7_f(sc) : s7_make_integer(sc, nb);
}

static s7_pointer g_qe_write_file(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-write-file");
    const char *name;
    char filename[MAX_FILENAME_SIZE];
    int nb;

    name = prim_str(sc, s7_car(args), "qe-write-file");
    canonicalize_absolute_path(s, filename, sizeof(filename), name);
    nb = eb_write_buffer(s->b, 0, s->b->total_size, filename);
    if (nb < 0)
        return s7_f(sc);
    return s7_make_integer(sc, nb);
}

/* (qe-with-buffer name thunk)
 *
 * Run THUNK with a temporary hidden window displaying buffer NAME, then
 * restore the previous active window.  The cleanup is done in C after the
 * call, so it runs on both the normal and the error path: qe_s7_call_proc()
 * catches Scheme errors internally and returns instead of longjmp-ing out
 * of this C frame, therefore no dynamic-wind is needed here (and a Scheme
 * dynamic-wind could not restore qs->active_window anyway).
 */
static s7_pointer g_qe_with_buffer(s7_scheme *sc, s7_pointer args)
{
    QEmacsState *qs;
    EditState *s, *save, *tmp;
    EditBuffer *b;
    const char *name;
    s7_pointer thunk, val = s7_f(sc);
    int ok;

    s = prim_window(sc, "qe-with-buffer");
    qs = s->qs;
    name = prim_str(sc, s7_car(args), "qe-with-buffer");
    thunk = s7_cadr(args);
    if (!s7_is_procedure(thunk))
        return qe_s7_raise(sc, "wrong-type-arg",
                           "qe-with-buffer: THUNK must be a procedure");
    b = qe_find_buffer_name(qs, name);
    if (!b)
        b = qe_find_buffer_filename(qs, name);
    if (!b)
        b = qe_new_buffer(qs, name, BC_REUSE | BF_SAVELOG | BF_UTF8);
    if (!b)
        return qe_s7_raise(sc, "out-of-memory",
                           "qe-with-buffer: cannot create buffer '%s'", name);
    /* a zero sized window can never be painted, even if something forces
     * a redisplay while the thunk runs */
    tmp = qe_new_window(b, 0, 0, 0, 0, WF_HIDDEN);
    if (!tmp)
        return s7_f(sc);

    save = qs->active_window;
    tmp->target_window = save;
    qs->active_window = tmp;
    ok = prim_protected_call(tmp, thunk, s7_nil(sc), "qe-with-buffer",
                              &val);

    /* restore the editor state whatever happened in the thunk */
    if (qe_check_window(qs, &tmp))
        edit_close(&tmp);
    if (qe_check_window(qs, &save))
        qs->active_window = save;
    else if (!qs->active_window)
        qs->active_window = qs->first_window;
    return ok ? val : s7_f(sc);
}

/***************************************************************/
/* Mode, variables and UI primitives                           */

static s7_pointer g_qe_mode(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-mode");

    (void)args;
    if (!s->mode || !s->mode->name)
        return s7_f(sc);
    return s7_make_string(sc, s->mode->name);
}

static s7_pointer g_qe_set_mode(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-set-mode");
    QEmacsState *qs = s->qs;
    const char *name;
    ModeDef *m;
    bool ok;

    name = prim_str(sc, s7_car(args), "qe-set-mode");
    m = qe_find_mode(qs, name, 0);
    if (!m)
        return s7_f(sc);
    if (edit_set_mode(s, m) < 0)
        return s7_f(sc);
    if (!qe_check_window(qs, &s))
        return s7_f(sc);
    ok = s->mode && strequal(s->mode->name, m->name);
    return s7_make_boolean(sc, ok);
}

static s7_pointer g_qe_get_var(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-get-var");
    const char *name;
    char buf[MAX_FILENAME_SIZE];
    int num = 0;

    name = prim_str(sc, s7_car(args), "qe-get-var");
    switch (qe_get_variable(s, name, buf, sizeof(buf), &num, 0)) {
    case VAR_NUMBER:
        return s7_make_integer(sc, num);
    case VAR_STRING:
    case VAR_CHARS:
    case VAR_STYLE:
        return s7_make_string(sc, buf);
    default:
        return s7_f(sc);                       /* unknown variable */
    }
}

static s7_pointer g_qe_set_var(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-set-var");
    const char *name;
    s7_pointer val;
    QVarType ret;

    name = prim_str(sc, s7_car(args), "qe-set-var");
    val = s7_cadr(args);
    if (s7_is_integer(val)) {
        s7_int num = s7_integer(val);
        if (num < INT_MIN || num > INT_MAX)
            return s7_f(sc);
        ret = qe_set_variable(s, name, NULL, (int)num);
    } else if (s7_is_string(val)) {
        ret = qe_set_variable(s, name, s7_string(val), 0);
    } else {
        return qe_s7_raise(sc, "wrong-type-arg",
                           "qe-set-var: value must be an integer or a string");
    }
    /* VAR_READONLY / VAR_INVALID / VAR_UNKNOWN are reported to the caller
     * as #f: unlike a silent status line message this cannot be missed. */
    switch (ret) {
    case VAR_NUMBER:
    case VAR_STRING:
    case VAR_CHARS:
    case VAR_STYLE:
        return s7_t(sc);
    default:
        return s7_f(sc);
    }
}

static s7_pointer g_qe_set_style(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-set-style");

    do_set_style(s, prim_str(sc, s7_car(args), "qe-set-style"),
                 prim_str(sc, s7_cadr(args), "qe-set-style"),
                 prim_str(sc, s7_caddr(args), "qe-set-style"));
    return s7_t(sc);
}

static s7_pointer g_qe_define_color(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-define-color");

    do_define_color(s, prim_str(sc, s7_car(args), "qe-define-color"),
                    prim_str(sc, s7_cadr(args), "qe-define-color"));
    return s7_t(sc);
}

static s7_pointer g_qe_message(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-message");
    const char *msg;

    /* put_status() strips leading '\007', '\006', '|', '~', '!', '&'
     * flags, so the "s7: " prefix is mandatory (constraint 6). */
    msg = prim_str(sc, s7_car(args), "qe-message");
    put_status(s, "s7: %s", msg);
    return s7_t(sc);
}

static s7_pointer g_qe_report_error(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-report-error");
    const char *msg;

    msg = prim_str(sc, s7_car(args), "qe-report-error");
    /* qe_s7_report_error() always prefixes "s7: " and records the message
     * in the *errors* buffer with the current file/line context. */
    qe_s7_report_error(s, s->b->filename[0] ? s->b->filename : s->b->name,
                       0, "qe-report-error", msg, NULL);
    return s7_t(sc);
}

static s7_pointer g_qe_redraw(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-redraw");

    (void)args;
    edit_invalidate(s, 0);
    do_refresh(s);
    return s7_t(sc);
}

/***************************************************************/
/* Timers                                                      */

typedef struct QES7Timer {
    struct QES7Timer *next;
    URLTimer *ti;               /* NULL for synchronously dispatched ones */
    int id;
    int64_t gc_id;              /* protected Scheme thunk */
} QES7Timer;

static QES7Timer *timer_list;
static int next_timer_id;

/* Run a protected Scheme procedure with the current window, then repaint.
 * Used by both the timer callback and the synchronous dispatch path. */
static void prim_call_thunk(s7_scheme *sc, int64_t gc_id, const char *context)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs;
    EditState *s;
    s7_pointer proc, val = s7_f(sc);

    if (!st->initialized || !sc)
        return;
    s = qe_s7_cur_window(sc);
    proc = qe_s7_gc_get(sc, gc_id);
    if (s && s7_is_procedure(proc)) {
        qs = s->qs;
        prim_protected_call(s, proc, s7_nil(sc), context, &val);
        qe_s7_gc_release(sc, gc_id);
        if (qe_check_window(qs, &s)) {
            edit_invalidate(s, 0);
            do_refresh(s);
        }
    } else {
        qe_s7_gc_release(sc, gc_id);
    }
}

static void prim_timer_cb(void *opaque)
{
    QES7Timer *t = opaque;
    QES7Timer **tp;

    /* the URL timer fired and is being freed by the event loop: unlink it
     * from our live list first so qe-cancel-timer cannot touch it again */
    for (tp = &timer_list; *tp; tp = &(*tp)->next) {
        if (*tp == t) {
            *tp = t->next;
            break;
        }
    }
    t->next = NULL;
    t->ti = NULL;
    if (prim_alive)
        prim_call_thunk(qe_s7_state()->sc, t->gc_id, "qe-add-timer");
    else if (qe_s7_state()->sc)
        qe_s7_gc_release(qe_s7_state()->sc, t->gc_id);
    qe_free(&t);
}

static s7_pointer g_qe_add_timer(s7_scheme *sc, s7_pointer args)
{
    QES7State *st;
    QEmacsState *qs;
    s7_pointer proc;
    int delay;
    int64_t hold_id;
    QES7Timer *t;

    prim_check(sc);
    (void)qe_s7_require_window(sc, "qe-add-timer");
    st = qe_s7_state();
    qs = st->qs;
    delay = (int)prim_int(sc, s7_car(args), "qe-add-timer");
    proc = s7_cadr(args);
    if (!s7_is_procedure(proc))
        return qe_s7_raise(sc, "wrong-type-arg",
                           "qe-add-timer: THUNK must be a procedure");
    if (delay <= 0 || !qs || !qs->up) {
        /* fire at once: scripts run before the event loop exists, so a
         * "deferred" callback would never run without it */
        hold_id = qe_s7_gc_hold(sc, proc);
        if (!hold_id)
            return s7_f(sc);
        prim_call_thunk(sc, hold_id, "qe-add-timer");
        return s7_f(sc);
    }
    t = qe_mallocz(QES7Timer);
    if (!t)
        return s7_f(sc);
    t->id = ++next_timer_id;
    t->gc_id = qe_s7_gc_hold(sc, proc);
    t->ti = url_add_timer(qs->up, delay, t, prim_timer_cb);
    if (!t->ti) {
        qe_s7_gc_release(sc, t->gc_id);
        qe_free(&t);
        return s7_f(sc);
    }
    t->next = timer_list;
    timer_list = t;
    return s7_make_integer(sc, t->id);
}

static s7_pointer g_qe_cancel_timer(s7_scheme *sc, s7_pointer args)
{
    QEmacsState *qs;
    QES7Timer **tp, *t;
    int id;

    prim_check(sc);
    (void)qe_s7_require_window(sc, "qe-cancel-timer");
    qs = qe_s7_state()->qs;
    id = (int)prim_int(sc, s7_car(args), "qe-cancel-timer");
    for (tp = &timer_list; (t = *tp) != NULL; tp = &t->next) {
        if (t->id == id) {
            *tp = t->next;
            if (t->ti && qs && qs->up)
                url_kill_timer(qs->up, &t->ti);
            qe_s7_gc_release(sc, t->gc_id);
            qe_free(&t);
            return s7_t(sc);
        }
    }
    return s7_f(sc);                           /* unknown or already fired */
}

/***************************************************************/
/* Asynchronous minibuffer input                               */

typedef struct QES7ReadString {
    struct QES7ReadString *next;
    int64_t gc_id;              /* protected Scheme callback */
    int dead;                   /* the plugin was shut down meanwhile */
} QES7ReadString;

static QES7ReadString *read_string_list;

static void prim_read_string_cb(void *opaque, char *buf,
                                CompletionDef *completion)
{
    QES7ReadString *rs = opaque;
    QES7ReadString **rp;
    QES7State *st = qe_s7_state();
    s7_scheme *sc = st->sc;

    (void)completion;
    for (rp = &read_string_list; *rp; rp = &(*rp)->next) {
        if (*rp == rs) {
            *rp = rs->next;
            break;
        }
    }
    if (!rs->dead && prim_alive && sc && st->initialized) {
        EditState *s = qe_s7_cur_window(sc);
        s7_pointer proc = qe_s7_gc_get(sc, rs->gc_id);

        if (s && s7_is_procedure(proc)) {
            QEmacsState *qs = s->qs;
            s7_pointer arg, val = s7_f(sc);

            if (buf)
                arg = s7_make_string(sc, buf);
            else
                arg = s7_f(sc);                /* canceled */
            prim_protected_call(s, proc, s7_cons(sc, arg, s7_nil(sc)),
                                "qe-read-string", &val);
            if (qe_check_window(qs, &s)) {
                edit_invalidate(s, 0);
                do_refresh(s);
            }
        }
        qe_s7_gc_release(sc, rs->gc_id);
    }
    qe_free(&buf);
    qe_free(&rs);
}

static s7_pointer g_qe_read_string(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-read-string");
    QEmacsState *qs = s->qs;
    s7_pointer cb;
    char *prompt = NULL, *input = NULL, *completion = NULL, *histname = NULL;
    StringArray *hist = NULL;
    QES7ReadString *rs;

    cb = s7_cadr(args);
    if (!s7_is_procedure(cb))
        return qe_s7_raise(sc, "wrong-type-arg",
                           "qe-read-string: CALLBACK must be a procedure");
    prompt = qe_strdup(prim_str(sc, s7_car(args), "qe-read-string"));
    {
        s7_pointer p = prim_opt(sc, args, 2);

        if (p)
            input = qe_strdup(prim_str(sc, p, "qe-read-string"));
    }
    {
        s7_pointer p = prim_opt(sc, args, 3);

        if (p)
            completion = qe_strdup(prim_str(sc, p, "qe-read-string"));
    }
    {
        s7_pointer p = prim_opt(sc, args, 4);

        if (p)
            histname = qe_strdup(prim_str(sc, p, "qe-read-string"));
    }
    if (histname)
        hist = qe_get_history(qs, histname);

    rs = qe_mallocz(QES7ReadString);
    if (!rs) {
        qe_free(&prompt);
        qe_free(&input);
        qe_free(&completion);
        qe_free(&histname);
        return s7_f(sc);
    }
    rs->gc_id = qe_s7_gc_hold(sc, cb);
    rs->next = read_string_list;
    read_string_list = rs;

    minibuffer_edit(s, input, prompt ? prompt : "", hist, completion,
                    prim_read_string_cb, rs);
    qe_free(&prompt);
    qe_free(&input);
    qe_free(&completion);
    qe_free(&histname);
    /* the callback may have completed synchronously (Abort / already
     * editing), in which case rs was already freed by now */
    return s7_t(sc);
}

static s7_pointer g_qe_shell_command(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-shell-command");
    QEmacsState *qs = s->qs;
    const char *cmd;

    cmd = prim_str(sc, s7_car(args), "qe-shell-command");
    qe_run_shell_command(s, cmd);
    qe_check_window(qs, &s);
    return s7_t(sc);
}

static s7_pointer g_qe_yank_text(s7_scheme *sc, s7_pointer args)
{
    EditState *s = prim_window(sc, "qe-yank-text");
    QEmacsState *qs = s->qs;
    s7_pointer p = prim_opt(sc, args, 0);
    EditBuffer *b;
    int index;

    if (!p) {
        index = qs->yank_current + 1;
    } else {
        index = (int)prim_int(sc, p, "qe-yank-text");
        if (index < 1 || index > NB_YANK_BUFFERS)
            return qe_s7_raise(sc, "invalid-argument",
                               "qe-yank-text: index must be in 1..%d",
                               NB_YANK_BUFFERS);
    }
    b = qs->yank_buffers[index - 1];
    if (!b)
        return s7_f(sc);
    return qe_s7_region_string(sc, b, 0, b->total_size);
}


/***************************************************************/
/* Registration                                                */

typedef struct PrimDef {
    const char *name;
    s7_function fn;
    s7_int required;
    s7_int optional;
    bool rest;
    const char *doc;
} PrimDef;

static const PrimDef prim_defs[] = {
{ "qe-point", g_qe_point, 0, 0, false,
  "(qe-point) -> integer\n\n"
  "Return the byte offset of point in the current buffer (0..point-max)." },

{ "qe-point-max", g_qe_point_max, 0, 0, false,
  "(qe-point-max) -> integer\n\n"
  "Return the size in bytes of the current buffer." },

{ "qe-goto-char", g_qe_goto_char, 1, 0, false,
  "(qe-goto-char pos) -> integer\n\n"
  "Move point to POS, clamped to the buffer boundaries.  Returns the new"
  " point." },

{ "qe-mark", g_qe_mark, 0, 0, false,
  "(qe-mark) -> integer\n\n"
  "Return the mark (region start) of the current buffer." },

{ "qe-set-mark", g_qe_set_mark, 0, 1, false,
  "(qe-set-mark pos) -> integer\n\n"
  "Set the mark to POS, clamped.  POS defaults to point.  Returns the new"
  " mark." },

{ "qe-line-number", g_qe_line_number, 0, 1, false,
  "(qe-line-number pos) -> integer\n\n"
  "Return the 1-based line number of POS (default: point)." },

{ "qe-column-number", g_qe_column_number, 0, 1, false,
  "(qe-column-number pos) -> integer\n\n"
  "Return the 0-based character column of POS (default: point)." },

{ "qe-bol", g_qe_bol, 0, 1, false,
  "(qe-bol pos) -> integer\n\n"
  "Return the offset of the beginning of the line containing POS (default:"
  " point).  Point does not move." },

{ "qe-eol", g_qe_eol, 0, 1, false,
  "(qe-eol pos) -> integer\n\n"
  "Return the offset of the end of the line containing POS (default:"
  " point), that is the offset of the newline character.  Point does not"
  " move." },

{ "qe-goto-line", g_qe_goto_line, 1, 1, false,
  "(qe-goto-line line col) -> integer\n\n"
  "Move point to 1-based LINE and 0-based COL (default 0).  Returns the new"
  " point." },

{ "qe-char-after", g_qe_char_after, 0, 1, false,
  "(qe-char-after pos) -> integer or #f\n\n"
  "Return the Unicode code point of the character at POS (default: point),"
  " or #f at end of buffer." },

{ "qe-buffer-string", g_qe_buffer_string, 0, 2, false,
  "(qe-buffer-string start end) -> string\n\n"
  "Return the text between START and END offsets as a UTF-8 string.  The"
  " conversion is charset and CRLF aware and binary safe (embedded NUL bytes"
  " are preserved); START defaults to 0 and END to point-max." },

{ "qe-insert", g_qe_insert, 0, 0, true,
  "(qe-insert str ...) -> integer\n\n"
  "Insert all STR arguments at point, in order.  Raises 'read-only-buffer"
  " in a read only buffer.  Returns the new point." },

{ "qe-delete-region", g_qe_delete_region, 2, 0, false,
  "(qe-delete-region start end) -> integer\n\n"
  "Delete the text between START and END (the two offsets may be given in"
  " any order and are clamped).  Point is adjusted.  Returns the number of"
  " deleted bytes." },

{ "qe-replace-string", g_qe_replace_string, 2, 1, false,
  "(qe-replace-string from to delimited) -> #t\n\n"
  "Replace every occurrence of FROM with TO from point to the end of the"
  " buffer, without asking for confirmation.  When DELIMITED is true only"
  " whole word matches are replaced." },

{ "qe-search-forward", g_qe_search_forward, 1, 2, false,
  "(qe-search-forward str bound no-move) -> (start . end) or #f\n\n"
  "Search the literal string STR from point up to BOUND (default:"
  " point-max).  On success point moves to the end of the match unless"
  " NO-MOVE is true, and the match range is returned as a cons cell." },

{ "qe-re-search-forward", g_qe_re_search_forward, 1, 2, false,
  "(qe-re-search-forward pattern bound flags) -> list or #f\n\n"
  "Search for the regular expression PATTERN from point up to BOUND"
  " (default: point-max).  FLAGS is a string containing any of 'i'"
  " (ignore case), 'm' (multi line, always on) and 's' (dot matches"
  " newline), or an integer bitmask of LRE_FLAG_* values.  The result is"
  " (start end (group1-start . group1-end) ...) where a group that did not"
  " participate is #f.  Point moves to the end of the match (an empty match"
  " still advances one character).  Raises 'invalid-regexp when PATTERN"
  " cannot be compiled." },

{ "qe-buffer-name", g_qe_buffer_name, 0, 0, false,
  "(qe-buffer-name) -> string\n\n"
  "Return the name of the current buffer." },

{ "qe-buffer-file-name", g_qe_buffer_file_name, 0, 0, false,
  "(qe-buffer-file-name) -> string or #f\n\n"
  "Return the file name of the current buffer, or #f if it is not visiting"
  " a file." },

{ "qe-buffer-modified?", g_qe_buffer_modified_p, 0, 0, false,
  "(qe-buffer-modified?) -> boolean\n\n"
  "Return #t if the current buffer has unsaved changes." },

{ "qe-read-only?", g_qe_read_only_p, 0, 0, false,
  "(qe-read-only?) -> boolean\n\n"
  "Return #t if the current buffer is read only." },

{ "qe-buffer-list", g_qe_buffer_list, 0, 1, false,
  "(qe-buffer-list include-system) -> list of strings\n\n"
  "Return the names of all buffers.  System buffers are filtered out unless"
  " INCLUDE-SYSTEM is true." },

{ "qe-switch-buffer", g_qe_switch_buffer, 1, 0, false,
  "(qe-switch-buffer name) -> boolean\n\n"
  "Display the buffer NAME in the current window.  Returns #f if there is"
  " no such buffer." },

{ "qe-get-buffer-create", g_qe_get_buffer_create, 1, 0, false,
  "(qe-get-buffer-create name) -> string\n\n"
  "Find or create the buffer NAME and return its name.  The current window"
  " is not switched." },

{ "qe-kill-buffer", g_qe_kill_buffer, 0, 2, false,
  "(qe-kill-buffer name force) -> #t or raises\n\n"
  "Kill the buffer NAME (default: the current buffer).  A modified buffer"
  " visiting a file is only killed when FORCE is true, otherwise a"
  " 'buffer-modified error is raised.  Never prompts." },

{ "qe-find-file", g_qe_find_file, 1, 0, false,
  "(qe-find-file path) -> boolean\n\n"
  "Open PATH in the current window and return #t on success.  A relative"
  " PATH is resolved against the process working directory (unlike the"
  " interactive find-file command which uses the current buffer directory);"
  " directories are opened in dired mode.  Use (qe-switch-buffer) to go"
  " back to the previous buffer." },

{ "qe-save-buffer", g_qe_save_buffer, 0, 0, false,
  "(qe-save-buffer) -> integer or raises\n\n"
  "Write the current buffer to its file and return the number of bytes"
  " written.  Raises 'no-file-name when the buffer is not visiting a file." },

{ "qe-write-file", g_qe_write_file, 1, 0, false,
  "(qe-write-file path) -> integer\n\n"
  "Write the whole current buffer to PATH without changing the visited file"
  " name.  Returns the number of bytes written, or #f on error." },

{ "qe-with-buffer", g_qe_with_buffer, 2, 0, false,
  "(qe-with-buffer name thunk) -> value of thunk\n\n"
  "Call THUNK with NAME as the current buffer, using a temporary hidden"
  " window, then restore the previous buffer, point and window.  The state"
  " is restored even when THUNK raises an error (the error is reported and"
  " #f is returned).  The display is never switched to NAME." },

{ "qe-mode", g_qe_mode, 0, 0, false,
  "(qe-mode) -> string\n\n"
  "Return the name of the major mode of the current buffer." },

{ "qe-set-mode", g_qe_set_mode, 1, 0, false,
  "(qe-set-mode name) -> boolean\n\n"
  "Switch the current buffer to the mode NAME.  Returns #f when the mode"
  " does not exist or cannot be set." },

{ "qe-get-var", g_qe_get_var, 1, 0, false,
  "(qe-get-var name) -> integer, string or #f\n\n"
  "Return the value of the QEmacs variable NAME, or #f if it is unknown." },

{ "qe-set-var", g_qe_set_var, 2, 0, false,
  "(qe-set-var name value) -> boolean\n\n"
  "Set the QEmacs variable NAME to the integer or string VALUE.  Returns #f"
  " (never a silent success) when the variable is read only or rejects the"
  " value; a read only variable is left unchanged.  Like M-x set-variable,"
  " an unknown NAME is created as a new user variable." },

{ "qe-set-style", g_qe_set_style, 3, 0, false,
  "(qe-set-style style property value) -> #t\n\n"
  "Set the CSS PROPERTY of the named style STYLE to VALUE.  Invalid names"
  " are reported in the *errors* buffer." },

{ "qe-define-color", g_qe_define_color, 2, 0, false,
  "(qe-define-color name value) -> #t\n\n"
  "Define the named color NAME with the CSS color VALUE." },

{ "qe-message", g_qe_message, 1, 0, false,
  "(qe-message str) -> #t\n\n"
  "Display STR in the status line.  The message is always prefixed with"
  " \"s7: \" so that a leading '~' or '|' cannot swallow it." },

{ "qe-report-error", g_qe_report_error, 1, 0, false,
  "(qe-report-error str) -> #t\n\n"
  "Report STR as an error: it is shown in the status line and appended to"
  " the *errors* buffer, always with the \"s7: \" prefix." },

{ "qe-redraw", g_qe_redraw, 0, 0, false,
  "(qe-redraw) -> #t\n\n"
  "Invalidate and redraw the current window." },

{ "qe-add-timer", g_qe_add_timer, 2, 0, false,
  "(qe-add-timer delay-ms thunk) -> integer or #f\n\n"
  "Call THUNK once after DELAY-MS milliseconds and redraw.  Returns a timer"
  " id for (qe-cancel-timer id).  When DELAY-MS is 0 or less, or when there"
  " is no event loop, THUNK is called immediately and #f is returned." },

{ "qe-cancel-timer", g_qe_cancel_timer, 1, 0, false,
  "(qe-cancel-timer id) -> boolean\n\n"
  "Cancel the timer ID returned by (qe-add-timer).  Returns #f when the"
  " timer has already fired or the id is unknown." },

{ "qe-read-string", g_qe_read_string, 2, 3, false,
  "(qe-read-string prompt callback init completion history) -> #t\n\n"
  "Read a string in the minibuffer, asynchronously.  CALLBACK is called with"
  " the entered string, or with #f if the input is canceled.  INIT is the"
  " initial input, COMPLETION the name of a completion definition and"
  " HISTORY the name of a history list." },

{ "qe-shell-command", g_qe_shell_command, 1, 0, false,
  "(qe-shell-command command) -> #t\n\n"
  "Run COMMAND asynchronously in a shell buffer (same as M-x shell-command)."
  "  The output appears in the *compilation* or shell buffer; the command"
  " runs in the editor process asynchronously, so point and buffers may"
  " change afterwards." },

{ "qe-yank-text", g_qe_yank_text, 0, 1, false,
  "(qe-yank-text index) -> string or #f\n\n"
  "Return the text of the kill ring entry INDEX (1..# NB_YANK_BUFFERS),"
  " default: the current entry.  Returns #f when the entry is empty." },
};

void qe_s7_register_editor_primitives(QES7State *st)
{
    s7_scheme *sc = st->sc;
    int i;

    if (!sc)
        return;
    prim_alive = 1;
    prim_catch_proc = s7_eval_c_string(sc,
        "(lambda (proc args)"
        "  (catch #t (lambda () (apply proc args))"
        "    (lambda (type info) (list 'qe--error type info))))");
    prim_catch_loc = s7_gc_protect(sc, prim_catch_proc);
    prim_error_sym = s7_make_symbol(sc, "qe--error");
    prim_error_sym_loc = s7_gc_protect(sc, prim_error_sym);
    for (i = 0; i < countof(prim_defs); i++) {
        const PrimDef *pd = &prim_defs[i];

        s7_define_function(sc, pd->name, pd->fn, pd->required, pd->optional,
                           pd->rest, pd->doc);
    }
}

/* Release every resource owned by this module.  Called from
 * qe_s7_shutdown() before s7_free(). */
void qe_s7_prim_shutdown(QES7State *st)
{
    QEmacsState *qs = st->qs;

    prim_alive = 0;
    if (st->sc && prim_catch_loc > 0) {
        s7_gc_unprotect_at(st->sc, prim_catch_loc);
        if (prim_error_sym_loc > 0)
            s7_gc_unprotect_at(st->sc, prim_error_sym_loc);
        prim_catch_loc = prim_error_sym_loc = 0;
        prim_catch_proc = prim_error_sym = NULL;
    }
    while (timer_list) {
        QES7Timer *t = timer_list;

        timer_list = t->next;
        if (t->ti && qs && qs->up)
            url_kill_timer(qs->up, &t->ti);
        if (st->sc && t->gc_id)
            qe_s7_gc_release(st->sc, t->gc_id);
        qe_free(&t);
    }
    /* pending minibuffer edits own their state: keep the structure but
     * release the Scheme reference and mark it dead so that a late
     * callback (editor exit) never calls into a freed s7 */
    {
        QES7ReadString *rs;

        for (rs = read_string_list; rs; rs = rs->next) {
            if (st->sc && rs->gc_id)
                qe_s7_gc_release(st->sc, rs->gc_id);
            rs->gc_id = 0;
            rs->dead = 1;
        }
    }
}
