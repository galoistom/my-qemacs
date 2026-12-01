/*
 * QEmacs s7 Scheme bridge - *scheme* interactive REPL (Wave 2 / Agent E)
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * A small IELM/Geiser style buffer backed by the L0 runtime in qe_s7.c:
 *
 *   s7> (define (sq x)
 *         (* x x))
 *   sq
 *   s7> (sq 9)
 *   81
 *   s7> 
 *
 * Layout invariant: everything before `S7ReplState.input_start` is read-only
 * history (prompts, echoed input, printed values, stdout), everything from
 * `input_start` to the end of the buffer is the expression being typed.
 *
 * The whole buffer lives in Scheme-REPL mode, whose local key table shadows
 * the global bindings for RET, DEL, C-a, M-p, M-n, C-c C-l and C-c C-d.
 *
 * Evaluation goes through qe_s7_eval_string() with st->repl_buf pointing at
 * this buffer, so captured stdout/stderr is appended to the REPL instead of
 * *messages*.  st->repl_buf is always reset to NULL afterwards, which puts
 * later output (hooks, timers, M-x s7-eval) back into *messages*.
 */

#include <string.h>
#include <stdio.h>

#include "qe_s7_internal.h"

#define REPL_BUFFER_NAME  "*scheme*"
#define REPL_PROMPT       "s7> "
#define REPL_HISTORY_NAME "s7-repl"
#define REPL_FILENAME     "<scheme-repl>"
#define REPL_INDENT_STEP  2

typedef struct S7ReplState {
    QEModeData base;
    int input_start;            /* offset of the first char of the input area */
    int history_pos;            /* current index into the REPL history */
} S7ReplState;

static ModeDef scheme_repl_mode;

/***************************************************************/
/* Small helpers                                               */

static S7ReplState *repl_get_state(EditBuffer *b, int create)
{
    S7ReplState *st;

    if (!b)
        return NULL;
    st = qe_get_buffer_mode_data(b, &scheme_repl_mode, NULL);
    if (!st && create) {
        st = (S7ReplState *)qe_create_buffer_mode_data(b, &scheme_repl_mode);
        if (st) {
            /* the buffer may already hold text (mode switched away and
               back): claim everything before input_start as history */
            st->input_start = 0;
            st->history_pos = 0;
        }
    }
    return st;
}

static void repl_clamp_state(S7ReplState *st, EditBuffer *b)
{
    if (st->input_start < 0)
        st->input_start = 0;
    if (st->input_start > b->total_size)
        st->input_start = b->total_size;
}

/* Copy [start, stop) of B into a fresh NUL terminated UTF-8 string. */
static char *repl_text(EditBuffer *b, int start, int stop, int *lenp)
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

/* Insert TEXT at OFFSET, painted with STYLE (0 = QE_STYLE_DEFAULT). */
static void repl_insert(EditBuffer *b, int offset, const char *text,
                        QETermStyle style)
{
    if (!text || !*text)
        return;
    if (offset < 0)
        offset = 0;
    if (offset > b->total_size)
        offset = b->total_size;
    b->cur_style = style;
    eb_insert_utf8_buf(b, offset, text, strlen(text));
    b->cur_style = QE_STYLE_DEFAULT;
}

static void repl_append(EditBuffer *b, const char *text, QETermStyle style)
{
    repl_insert(b, b->total_size, text, style);
}

/* Replace the input area with TEXT and move point to its end. */
static void repl_set_input(EditState *s, S7ReplState *st, const char *text)
{
    EditBuffer *b = s->b;

    repl_clamp_state(st, b);
    if (b->total_size > st->input_start)
        eb_delete_range(b, st->input_start, b->total_size);
    repl_insert(b, st->input_start, text ? text : "", QE_STYLE_DEFAULT);
    s->offset = b->total_size;
}

/* Terminate the last line when needed: captured (display ...) output and
   printed values do not always end with a newline. */
static void repl_ensure_newline(EditBuffer *b)
{
    int prev;

    if (b->total_size > 0 && eb_prevc(b, b->total_size, &prev) != '\n')
        repl_append(b, "\n", QE_STYLE_DEFAULT);
}

/* Print a fresh prompt and mark the (still empty) input area. */
static void repl_prompt(EditState *s, S7ReplState *st)
{
    EditBuffer *b = s->b;

    repl_ensure_newline(b);
    repl_append(b, REPL_PROMPT, QE_STYLE_DEFAULT);
    st->input_start = b->total_size;
    s->offset = b->total_size;
}

/* Symbol characters accepted by C-c C-d (s7 identifiers, no delimiters). */
static int repl_symbol_char(char32_t c)
{
    if (c >= 128)
        return 1;
    if (qe_isalnum(c))
        return 1;
    return c && strchr("!$%&*/:<=>?^_~+-.@", (int)c) != NULL;
}

static void repl_symbol_at(EditBuffer *b, int offset, int *startp, int *endp)
{
    int start = offset, end = offset, prev, next;
    char32_t c;

    while (start > 0) {
        c = eb_prevc(b, start, &prev);
        if (!repl_symbol_char(c))
            break;
        start = prev;
    }
    while (end < b->total_size) {
        c = eb_nextc(b, end, &next);
        if (!repl_symbol_char(c))
            break;
        end = next;
    }
    *startp = start;
    *endp = end;
}

/***************************************************************/
/* Reader scan: paren balance, strings, comments               */

/* Scan [start, end) the way the s7 reader would.  Returns 1 when the text
   is a complete datum sequence (all parens closed, no open string or block
   comment), 0 when it needs a continuation line.  *DEPTHP receives the
   number of open parens at the end of the region. */
static int repl_scan(EditBuffer *b, int start, int end, int *depthp)
{
    int pos = start, next;
    int depth = 0;
    int in_string = 0, in_block = 0, in_line = 0;
    int complete;

    while (pos < end) {
        char32_t c = eb_nextc(b, pos, &next);
        char32_t c2;

        if (in_line) {
            if (c == '\n')
                in_line = 0;
            pos = next;
            continue;
        }
        if (in_block) {
            c2 = (next < end) ? eb_nextc(b, next, &pos) : 0;
            if (c == '#' && c2 == '|')
                in_block++;
            else if (c == '|' && c2 == '#')
                in_block--;
            else
                pos = next;
            continue;
        }
        if (in_string) {
            if (c == '\\') {
                pos = (next < end) ? eb_next(b, next) : end;
            } else {
                if (c == '"')
                    in_string = 0;
                pos = next;
            }
            continue;
        }
        switch (c) {
        case ';':
            in_line = 1;
            pos = next;
            break;
        case '"':
            in_string = 1;
            pos = next;
            break;
        case '(':
        case '[':
            depth++;
            pos = next;
            break;
        case ')':
        case ']':
            if (depth > 0)
                depth--;
            pos = next;
            break;
        case '#':
            /* #| block comment |#, #\char literals, #( vectors */
            if (next < end) {
                c2 = eb_nextc(b, next, &pos);
                if (c2 == '|') {
                    in_block = 1;
                    break;
                }
                if (c2 == '\\') {
                    /* skip the character and an optional name (#\space) */
                    int p = pos;

                    if (p < end)
                        p = eb_next(b, p);
                    while (p < end) {
                        char32_t cc = eb_nextc(b, p, &next);
                        if (!qe_isalnum(cc) && cc != '-')
                            break;
                        p = next;
                    }
                    pos = p;
                    break;
                }
                if (c2 == '(' || c2 == '[')
                    depth++;
                break;
            }
            pos = next;
            break;
        default:
            pos = next;
            break;
        }
    }
    if (depthp)
        *depthp = depth;
    complete = (depth == 0 && !in_string && !in_block);
    return complete;
}

/***************************************************************/
/* Value and error rendering                                   */

/* Render VAL with s7's `write' printer.  Returns 0 for values that are not
   worth echoing (#<unspecified>, empty string from (display ...)).  The
   caller owns *TEXTP (qe_free). */
static int repl_value_text(EditState *s, s7_pointer val, char **textp,
                           QETermStyle *stylep)
{
    QES7State *q = qe_s7_state();
    s7_scheme *sc;
    s7_pointer port;
    const char *str = NULL;
    char *copy = NULL;
    int64_t id;

    (void)s;
    *textp = NULL;
    *stylep = QE_STYLE_DEFAULT;
    if (!q || !q->initialized || !val)
        return 0;
    sc = q->sc;
    if (!sc)
        return 0;

    if (s7_is_number(val))
        *stylep = QE_STYLE_NUMBER;
    else if (s7_is_string(val) || s7_is_character(val))
        *stylep = QE_STYLE_STRING;

    /* keep VAL alive while the printer allocates */
    id = qe_s7_gc_hold(sc, val);
    port = s7_open_output_string(sc);
    if (port) {
        s7_write(sc, val, port);
        str = s7_get_output_string(sc, port);
        if (str)
            copy = qe_strdup(str);
        s7_close_output_port(sc, port);
    }
    qe_s7_gc_release(sc, id);

    if (!copy || !copy[0]) {
        qe_free(&copy);
        return 0;
    }
    if (strstart(copy, "#<unspecified>", NULL)
    ||  strstart(copy, "#<undefined>", NULL)) {
        qe_free(&copy);
        return 0;
    }
    *textp = copy;
    return 1;
}

/* Fetch the last "file:line: s7: message" record built by the L0 runtime. */
static char *repl_last_error(EditState *s)
{
    QES7State *q = qe_s7_state();
    s7_pointer val = NULL;
    char *res = NULL;

    if (!q || !q->initialized)
        return NULL;
    if (!qe_s7_eval_string(s, "(qe--last-error)", REPL_FILENAME, 1, NULL,
                           &val))
        return NULL;
    if (val && s7_is_string(val)) {
        const char *str = s7_string(val);

        if (str && *str)
            res = qe_strdup(str);
    }
    return res;
}

/***************************************************************/
/* Commands                                                    */

/* M-x scheme-repl: find or create *scheme*, splitting the window when the
   buffer is not visible in any window. */
static void do_scheme_repl(EditState *s)
{
    QEmacsState *qs = s->qs;
    EditState *e;
    EditBuffer *b;
    S7ReplState *st;

    if (s->flags & (WF_POPUP | WF_MINIBUF))
        return;

    b = qe_find_buffer_name(qs, REPL_BUFFER_NAME);
    if (!b) {
        b = qe_new_buffer(qs, REPL_BUFFER_NAME,
                          BF_SAVELOG | BF_UTF8 | BF_STYLE1);
        if (!b) {
            put_error(s, "Cannot create %s buffer", REPL_BUFFER_NAME);
            return;
        }
        b->flags &= ~BF_READONLY;
        b->default_mode = &scheme_repl_mode;
        /* initial prompt; mode_init() keeps an existing one */
        repl_insert(b, 0, REPL_PROMPT, QE_STYLE_DEFAULT);
    }

    e = eb_find_window(b, NULL);
    if (e) {
        qs->active_window = s = e;
    } else {
        EditState *e2 = qe_split_window(s, SW_STACKED, 50);

        if (e2) {
            qs->active_window = s = e2;
        }
    }
    if (s->b != b)
        switch_to_buffer(s, b);
    else if (s->mode != &scheme_repl_mode)
        edit_set_mode(s, &scheme_repl_mode);

    st = repl_get_state(b, 1);
    if (!st) {
        put_error(s, "Cannot allocate %s state", scheme_repl_mode.name);
        return;
    }
    repl_clamp_state(st, b);
    if (b->total_size == 0) {
        repl_insert(b, 0, REPL_PROMPT, QE_STYLE_DEFAULT);
        st->input_start = b->total_size;
    }
    s->offset = b->total_size;
    put_status(s, "s7: Scheme REPL, RET sends, M-p/M-n history, C-c C-l clears");
}

/* RET */
static void do_s7_repl_send(EditState *s)
{
    QEmacsState *qs = s->qs;
    EditBuffer *b = s->b;
    QES7State *q = qe_s7_state();
    S7ReplState *st = repl_get_state(b, 0);
    s7_pointer val = NULL;
    StringArray *hist;
    char *code;
    char indent[128];
    int ok, interrupted, depth = 0, line = 0, col = 0, spaces;

    if (!st || !q || s->mode != &scheme_repl_mode)
        return;
    repl_clamp_state(st, b);

    if (s->offset < st->input_start) {
        /* point is on previous input or output: copy that line into the
           input area instead of evaluating it */
        int start = eb_goto_bol(b, s->offset);
        int end = min_int(eb_goto_eol(b, s->offset), st->input_start);
        char *text = repl_text(b, start, end, NULL);
        const char *p = text ? text : "";

        if (strstart(p, REPL_PROMPT, NULL))
            p += strlen(REPL_PROMPT);
        repl_append(b, p, QE_STYLE_DEFAULT);
        s->offset = b->total_size;
        qe_free(&text);
        return;
    }

    if (b->total_size == st->input_start) {
        /* empty input: do not evaluate anything, just start a new line */
        repl_append(b, "\n", QE_STYLE_DEFAULT);
        repl_prompt(s, st);
        return;
    }

    code = repl_text(b, st->input_start, b->total_size, NULL);
    if (!code)
        return;

    if (!repl_scan(b, st->input_start, b->total_size, &depth)) {
        /* incomplete datum: auto continuation with indentation */
        spaces = clamp_int(depth * REPL_INDENT_STEP, 0,
                           (int)sizeof(indent) - 2);
        repl_append(b, "\n", QE_STYLE_DEFAULT);
        if (spaces > 0) {
            memset(indent, ' ', spaces);
            indent[spaces] = '\0';
            repl_append(b, indent, QE_STYLE_DEFAULT);
        }
        s->offset = b->total_size;
        qe_free(&code);
        return;
    }

    eb_get_pos(b, &line, &col, st->input_start);
    line += 1;

    hist = qe_get_history(qs, REPL_HISTORY_NAME);
    if (hist) {
        add_string(hist, code, 0);
        st->history_pos = hist->nb_items;
    }

    /* close the echoed input line: output is appended below it */
    repl_append(b, "\n", QE_STYLE_DEFAULT);

    q->repl_buf = b;
    ok = qe_s7_eval_string(s, code, REPL_FILENAME, line, NULL, &val);
    interrupted = q->interrupted;
    q->repl_buf = NULL;         /* later output goes back to *messages* */
    qe_free(&code);

    /* the evaluated code may have killed the buffer or closed the window */
    if (!qe_check_buffer(qs, &b))
        return;
    if (!qe_check_window(qs, &s) || s->b != b)
        return;
    st = repl_get_state(b, 0);
    if (!st)
        return;

    repl_ensure_newline(b);
    if (ok) {
        char *text = NULL;
        QETermStyle style = QE_STYLE_DEFAULT;

        if (repl_value_text(s, val, &text, &style)) {
            repl_append(b, text, style);
            repl_append(b, "\n", style);
        }
        qe_free(&text);
    } else if (interrupted) {
        repl_append(b, "s7: evaluation interrupted\n", QE_STYLE_ERROR);
    } else {
        char *msg = repl_last_error(s);

        repl_append(b, msg ? msg : "s7: evaluation error", QE_STYLE_ERROR);
        repl_append(b, "\n", QE_STYLE_ERROR);
        qe_free(&msg);
    }

    repl_prompt(s, st);
}

/* DEL */
static void do_s7_repl_backward_delete(EditState *s)
{
    EditBuffer *b = s->b;
    S7ReplState *st = repl_get_state(b, 0);
    int offset, prev;

    if (!st || s->mode != &scheme_repl_mode)
        return;
    repl_clamp_state(st, b);
    offset = s->offset;
    if (offset <= st->input_start)
        return;                 /* never delete the prompt or history */
    prev = eb_prev(b, offset);
    if (prev < st->input_start)
        prev = st->input_start;
    eb_delete_range(b, prev, offset);
    s->offset = prev;
}

/* C-a */
static void do_s7_repl_bol(EditState *s)
{
    EditBuffer *b = s->b;
    S7ReplState *st = repl_get_state(b, 0);

    if (!st || s->mode != &scheme_repl_mode)
        return;
    repl_clamp_state(st, b);
    if (s->offset > st->input_start)
        s->offset = st->input_start;
    else
        s->offset = eb_goto_bol(b, s->offset > 0 ? s->offset : 0);
}

/* M-p */
static void do_s7_repl_prev_history(EditState *s)
{
    EditBuffer *b = s->b;
    S7ReplState *st = repl_get_state(b, 0);
    StringArray *hist;

    if (!st || s->mode != &scheme_repl_mode)
        return;
    hist = qe_get_history(s->qs, REPL_HISTORY_NAME);
    if (!hist || hist->nb_items == 0) {
        put_status(s, "s7: empty REPL history");
        return;
    }
    if (st->history_pos > hist->nb_items)
        st->history_pos = hist->nb_items;
    if (st->history_pos > 0)
        st->history_pos--;
    repl_set_input(s, st, hist->items[st->history_pos]->str);
}

/* M-n */
static void do_s7_repl_next_history(EditState *s)
{
    EditBuffer *b = s->b;
    S7ReplState *st = repl_get_state(b, 0);
    StringArray *hist;

    if (!st || s->mode != &scheme_repl_mode)
        return;
    hist = qe_get_history(s->qs, REPL_HISTORY_NAME);
    if (!hist || hist->nb_items == 0) {
        put_status(s, "s7: empty REPL history");
        return;
    }
    if (st->history_pos < hist->nb_items)
        st->history_pos++;
    if (st->history_pos >= hist->nb_items) {
        st->history_pos = hist->nb_items;
        repl_set_input(s, st, "");
    } else {
        repl_set_input(s, st, hist->items[st->history_pos]->str);
    }
}

/* C-c C-l */
static void do_s7_repl_clear(EditState *s)
{
    EditBuffer *b = s->b;
    S7ReplState *st = repl_get_state(b, 0);
    int keep;

    if (!st || s->mode != &scheme_repl_mode)
        return;
    repl_clamp_state(st, b);
    /* keep the line holding the prompt: input_start points just after it, so
       drop everything before the beginning of that line */
    keep = eb_goto_bol(b, st->input_start);
    if (keep > 0)
        eb_delete_range(b, 0, keep);      /* input_start is shifted by the callback */
    repl_clamp_state(st, b);
    s->offset = b->total_size;
    put_status(s, "s7: REPL output cleared");
}

/* C-c C-d */
static void do_s7_repl_doc(EditState *s)
{
    EditBuffer *b = s->b;
    S7ReplState *st = repl_get_state(b, 0);
    DynBuf db;
    char expr[256];
    char first_line[256];
    char *symbol = NULL;
    char *doc = NULL;
    const char *p;
    s7_pointer val = NULL;
    int start = 0, end = 0, len = 0, offset;

    if (!st || s->mode != &scheme_repl_mode)
        return;
    repl_symbol_at(b, s->offset, &start, &end);
    if (start == end) {
        put_status(s, "s7: no symbol at point");
        return;
    }
    symbol = repl_text(b, start, end, &len);
    if (!symbol || len == 0 || len > 120) {
        qe_free(&symbol);
        put_status(s, "s7: no symbol at point");
        return;
    }
    snprintf(expr, sizeof(expr), "(documentation (quote %s))", symbol);
    if (!qe_s7_eval_string(s, expr, REPL_FILENAME, 1, NULL, &val)
    ||  !val || !s7_is_string(val)) {
        put_status(s, "s7: no documentation for %s", symbol);
        qe_free(&symbol);
        return;
    }
    {
        const char *str = s7_string(val);

        doc = qe_strdup(str ? str : "");
    }
    /* the evaluation may have killed the buffer or closed the window */
    if (!qe_check_buffer(s->qs, &b) || !qe_check_window(s->qs, &s)
    ||  s->b != b || !repl_get_state(b, 0)) {
        qe_free(&doc);
        qe_free(&symbol);
        return;
    }
    if (!doc || !doc[0]) {
        put_status(s, "s7: no documentation for %s", symbol);
        qe_free(&doc);
        qe_free(&symbol);
        return;
    }

    /* Build a comment block for the documentation and insert it just above
       the prompt line, so the prompt and the input area stay untouched. */
    dbuf_init(&db);
    dbuf_printf(&db, ";; %s\n", symbol);
    pstrcpy(first_line, sizeof(first_line), doc);
    {
        char *nl = strchr(first_line, '\n');

        if (nl)
            *nl = '\0';
    }
    for (p = doc; *p; ) {
        const char *eol = strchr(p, '\n');
        int n = eol ? (int)(eol - p) : (int)strlen(p);

        dbuf_printf(&db, ";;   %.*s\n", n, p);
        p = eol ? eol + 1 : p + strlen(p);
    }
    dbuf_putc(&db, 0);
    if (!db.error)
        db.size--;
    if (db.buf) {
        repl_clamp_state(st, b);
        offset = eb_goto_bol(b, st->input_start);
        repl_insert(b, offset, (const char *)db.buf, QE_STYLE_COMMENT);
        /* the offset callback shifted input_start with the insertion */
        s->offset = b->total_size;
        put_status(s, "s7: %s", first_line);
    }
    dbuf_free(&db);
    qe_free(&doc);
    qe_free(&symbol);
}

static const CmdDef s7_repl_commands[] = {
    CMD2("scheme-repl", "",
         "Start the s7 Scheme interaction buffer (*scheme*)",
         do_scheme_repl, ES, "")
    CMD2("s7-repl-send", "",
         "Send the input area to s7 (or continue a multi-line expression)",
         do_s7_repl_send, ES, "")
    CMD2("s7-repl-backward-delete", "",
         "Delete one character of the REPL input (never the prompt)",
         do_s7_repl_backward_delete, ES, "")
    CMD2("s7-repl-bol", "",
         "Move to the start of the REPL input area",
         do_s7_repl_bol, ES, "")
    CMD2("s7-repl-prev-history", "",
         "Replace the REPL input with the previous history entry",
         do_s7_repl_prev_history, ES, "")
    CMD2("s7-repl-next-history", "",
         "Replace the REPL input with the next history entry",
         do_s7_repl_next_history, ES, "")
    CMD2("s7-repl-clear", "",
         "Clear the REPL output, keep the current prompt",
         do_s7_repl_clear, ES, "")
    CMD2("s7-repl-doc", "",
         "Show the s7 documentation of the symbol at point",
         do_s7_repl_doc, ES, "")
};

static const char * const s7_repl_bindings[] = {
    "RET",   "s7-repl-send",
    "DEL",   "s7-repl-backward-delete",
    "C-a",   "s7-repl-bol",
    "M-p",   "s7-repl-prev-history",
    "M-n",   "s7-repl-next-history",
    "C-c C-l", "s7-repl-clear",
    "C-c C-d", "s7-repl-doc",
    NULL
};

/***************************************************************/
/* Mode definition                                             */

static int scheme_repl_mode_init(EditState *s, EditBuffer *b, int flags)
{
    S7ReplState *st = repl_get_state(b, 1);

    if (!st)
        return -1;
    if (flags & MODEF_NEWINSTANCE) {
        st->input_start = 0;
        st->history_pos = 0;
        eb_add_callback(b, eb_offset_callback, &st->input_start, 0);
        if (b->total_size == 0)
            repl_insert(b, 0, REPL_PROMPT, QE_STYLE_DEFAULT);
        st->input_start = b->total_size;
    }
    repl_clamp_state(st, b);
    if (s) {
        s->offset = b->total_size;
        /* offset_top must stay on a line boundary */
        if (s->offset_top > b->total_size)
            s->offset_top = eb_goto_bol(b, b->total_size);
    }
    return 0;
}

static void scheme_repl_mode_free(EditBuffer *b, void *state)
{
    S7ReplState *st = state;

    if (!st)
        return;
    eb_free_callback(b, eb_offset_callback, &st->input_start);
}

void qe_s7_repl_init(QEmacsState *qs)
{
    ModeDef *scheme;
    int i;

    if (!qs)
        return;
    /* the Scheme syntax mode may be registered by another module; keep it
       as the fallback for key and function inheritance */
    scheme = qe_find_mode(qs, "Scheme", 0);

    memcpy(&scheme_repl_mode, &text_mode, offsetof(ModeDef, first_key));
    scheme_repl_mode.name = "Scheme-REPL";
    scheme_repl_mode.desc = "s7 Scheme interaction buffer";
    scheme_repl_mode.flags |= MODEF_NOCMD | MODEF_NO_TRAILING_BLANKS;
    scheme_repl_mode.buffer_instance_size = sizeof(S7ReplState);
    scheme_repl_mode.mode_init = scheme_repl_mode_init;
    scheme_repl_mode.mode_free = scheme_repl_mode_free;
    scheme_repl_mode.fallback = scheme;

    /* Registered without MODEF_SYNTAX on purpose: the text handling
       functions already come from text_mode (memcpy above) and syntax modes
       get the editor's automatic paren pairing, which would keep every input
       balanced and defeat the auto continuation of multi-line expressions. */
    qe_register_mode(qs, &scheme_repl_mode, MODEF_VIEW | MODEF_NOCMD);
    qe_register_commands(qs, &scheme_repl_mode, s7_repl_commands,
                         countof(s7_repl_commands));

    for (i = 0; s7_repl_bindings[i]; i += 2) {
        qe_register_bindings(qs, &scheme_repl_mode.first_key,
                             s7_repl_bindings[i + 1], s7_repl_bindings[i]);
    }
}

void qe_s7_repl_shutdown(QES7State *st)
{
    if (st)
        st->repl_buf = NULL;
}
