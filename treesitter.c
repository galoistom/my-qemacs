/*
 * Tree-sitter support for QEmacs.
 *
 * Copyright (c) 2026.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qe.h"
#include "treesitter.h"

#include <tree_sitter/api.h>

#ifndef CONFIG_WIN32
#include <dlfcn.h>
#include <regex.h>
#include <unistd.h>
#endif

typedef const TSLanguage *(*TSLanguageFunc)(void);

typedef struct TSBufferState {
    QEModeData base;

    TSParser *parser;
    TSTree *tree;
    TSNode root;
    TSQuery *highlights;
    TSQueryCursor *cursor;
    const TSLanguage *language;
    void *grammar_handle;

    int ready;
    int dirty;
    int tried;

    int *byte_map;
    int byte_map_size;
    int *style_prio;
    int style_prio_size;

    uint32_t regex_count;
#ifndef CONFIG_WIN32
    regex_t *regex_cache;
    int *regex_valid;
    int *regex_tried;
#endif
    char *pred_text;
    int pred_text_size;
    uint32_t pred_match_id;
    int pred_match_ok;
} TSBufferState;

typedef struct TSReadContext {
    EditBuffer *b;
    char buf[4096];
} TSReadContext;

static const char *ts_read(void *payload, uint32_t byte_index,
                           TSPoint position, uint32_t *bytes_read)
{
    TSReadContext *ctx = payload;
    int len;

    (void)position;

    len = eb_read(ctx->b, (int)byte_index, ctx->buf, sizeof(ctx->buf));
    *bytes_read = len > 0 ? len : 0;
    return len > 0 ? ctx->buf : NULL;
}

static void ts_count_nodes(TSNode node, int depth,
                           long *node_count, long *error_count)
{
    uint32_t i, n;

    (*node_count)++;
    if (ts_node_is_error(node) || ts_node_is_missing(node))
        (*error_count)++;

    if (depth > 1000)
        return;
    n = ts_node_child_count(node);
    for (i = 0; i < n; i++)
        ts_count_nodes(ts_node_child(node, i), depth + 1,
                       node_count, error_count);
}

static const char *ts_grammar_path(EditState *s, char *buf, int size)
{
    const char *path = getenv("QE_TREESITTER_GRAMMAR");
    char pattern[MAX_FILENAME_SIZE];

    if (path && *path)
        return path;
    if (s && s->mode && s->mode->ts_grammar)
        path = s->mode->ts_grammar;
    else
        path = "libtree-sitter-racket.so";

    if (strchr(path, '/'))
        return path;

#ifndef CONFIG_WIN32
    if (get_homedir(buf, size, NULL)) {
        append_filename(buf, size, ".qe");
        append_filename(buf, size, "tree-sitter");
        append_filename(buf, size, path);
        if (access(buf, R_OK) == 0)
            return buf;
    }
    if (s && s->qs) {
        snprintf(pattern, sizeof(pattern), "tree-sitter/%s", path);
        if (qe_find_resource_file(s->qs, buf, size, pattern) >= 0)
            return buf;
    }
    snprintf(buf, size, "./%s", path);
    if (access(buf, R_OK) == 0)
        return buf;
#endif
    return path;
}

static const char *ts_grammar_symbol(EditState *s)
{
    const char *symbol = getenv("QE_TREESITTER_SYMBOL");

    if (symbol && *symbol)
        return symbol;
    if (s && s->mode && s->mode->ts_symbol)
        return s->mode->ts_symbol;
    return "tree_sitter_racket";
}

static int ts_load_file(const char *path, char **bufp, int *sizep)
{
    FILE *f;
    long size;
    char *buf;

    f = fopen(path, "rb");
    if (!f)
        return -1;
    if (fseek(f, 0, SEEK_END) < 0 || (size = ftell(f)) < 0
    ||  size > 64 * 1024 * 1024 || fseek(f, 0, SEEK_SET) < 0) {
        fclose(f);
        return -1;
    }
    buf = qe_malloc_array(char, size + 1);
    if (!buf) {
        fclose(f);
        return -1;
    }
    if (size > 0 && fread(buf, 1, size, f) != (size_t)size) {
        qe_free(&buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    buf[size] = '\0';
    *bufp = buf;
    *sizep = (int)size;
    return 0;
}

static int ts_load_query_source(QEmacsState *qs, const char *path,
                                char **bufp, int *sizep)
{
    char full[MAX_FILENAME_SIZE];

    if (!path || !*path)
        return -1;

#ifndef CONFIG_WIN32
    if (path[0] != '/') {
        if (get_homedir(full, sizeof(full), NULL)) {
            append_filename(full, sizeof(full), ".qe");
            append_filename(full, sizeof(full), path);
            if (access(full, R_OK) == 0 && ts_load_file(full, bufp, sizep) == 0)
                return 0;
        }
    }
#endif
    if (qe_find_resource_file(qs, full, sizeof(full), path) >= 0) {
        if (ts_load_file(full, bufp, sizep) == 0)
            return 0;
    }
    return ts_load_file(path, bufp, sizep);
}

static void ts_capture_style(const char *name,
                             QETermStyle *stylep, int *priop)
{
    QETermStyle style = 0;
    int prio = 0;

    if (strequal(name, "comment") || strstart(name, "comment.", NULL)) {
        style = QE_STYLE_COMMENT;
        prio = 100;
    } else
    if (strstart(name, "string.", NULL)) {
        style = QE_STYLE_STRING_Q;
        prio = 55;
    } else
    if (strstart(name, "string", NULL)) {
        style = QE_STYLE_STRING;
        prio = 50;
    } else
    if (strstart(name, "escape", NULL)) {
        style = QE_STYLE_STRING_Q;
        prio = 60;
    } else
    if (strstart(name, "number", NULL)) {
        style = QE_STYLE_NUMBER;
        prio = 65;
    } else
    if (strstart(name, "constant.builtin", NULL)) {
        style = QE_STYLE_TYPE;
        prio = 60;
    } else
    if (strstart(name, "constant", NULL)) {
        style = QE_STYLE_PREPROCESS;
        prio = 60;
    } else
    if (strstart(name, "keyword", NULL)) {
        style = QE_STYLE_KEYWORD;
        prio = 70;
    } else
    if (strstart(name, "operator", NULL)) {
        style = QE_STYLE_FUNCTION;
        prio = 65;
    } else
    if (strequal(name, "function.head")) {
        style = QE_STYLE_FUNCTION;
        prio = 40;
    } else
    if (strstart(name, "function", NULL)) {
        style = QE_STYLE_FUNCTION;
        prio = 70;
    } else
    if (strstart(name, "type", NULL)) {
        style = QE_STYLE_TYPE;
        prio = 70;
    } else
    if (strstart(name, "attribute", NULL)) {
        style = QE_STYLE_PREPROCESS;
        prio = 55;
    } else
    if (strstart(name, "constructor", NULL)) {
        style = QE_STYLE_TYPE;
        prio = 55;
    } else
    if (strstart(name, "property", NULL)) {
        style = QE_STYLE_VARIABLE;
        prio = 25;
    } else
    if (strstart(name, "label", NULL)) {
        style = QE_STYLE_TYPE;
        prio = 30;
    } else
    if (strstart(name, "embedded", NULL)) {
        style = QE_STYLE_PREPROCESS;
        prio = 50;
    } else
    if (strequal(name, "variable.parameter")
    ||  strequal(name, "variable.builtin")) {
        style = QE_STYLE_TYPE;
        prio = 45;
    } else
    if (strstart(name, "variable", NULL)) {
        style = QE_STYLE_VARIABLE;
        prio = 10;
    } else
    if (strstart(name, "punctuation", NULL)) {
        style = 0;
        prio = 0;
    } else
    if (strstart(name, "error", NULL)) {
        style = QE_STYLE_ERROR;
        prio = 110;
    }
    *stylep = style;
    *priop = prio;
}

static int ts_lower_bound(const int *map, int lo, int hi, int value)
{
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (map[mid] < value)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static const char *ts_node_text(TSBufferState *ts, TSNode node, int *lenp)
{
    int start = (int)ts_node_start_byte(node);
    int end = (int)ts_node_end_byte(node);
    int len = end - start;

    if (len < 0 || len > 1024 * 1024)
        return NULL;
    if (len + 1 > ts->pred_text_size) {
        if (!qe_realloc_array(&ts->pred_text, len + 1))
            return NULL;
        ts->pred_text_size = len + 1;
    }
    if (len > 0 && eb_read(ts->base.b, start, ts->pred_text, len) != len)
        return NULL;
    ts->pred_text[len] = '\0';
    *lenp = len;
    return ts->pred_text;
}

#ifndef CONFIG_WIN32
static regex_t *ts_get_regex(TSBufferState *ts, uint32_t string_id)
{
    const char *source;
    uint32_t source_len;
    char *pattern;
    int rc;

    if (string_id >= ts->regex_count)
        return NULL;
    if (!ts->regex_tried[string_id]) {
        ts->regex_tried[string_id] = 1;
        source = ts_query_string_value_for_id(ts->highlights, string_id,
                                              &source_len);
        if (source && source_len > 0) {
            pattern = qe_malloc_array(char, source_len + 1);
            if (pattern) {
                memcpy(pattern, source, source_len);
                pattern[source_len] = '\0';
                rc = regcomp(&ts->regex_cache[string_id], pattern,
                             REG_EXTENDED | REG_NOSUB);
                if (rc == 0)
                    ts->regex_valid[string_id] = 1;
                qe_free(&pattern);
            }
        }
    }
    return ts->regex_valid[string_id] ? &ts->regex_cache[string_id] : NULL;
}

static int ts_match_regex(TSBufferState *ts, TSNode node,
                          uint32_t string_id, int negate)
{
    regex_t *regex;
    const char *text;
    int text_len, found;

    regex = ts_get_regex(ts, string_id);
    if (!regex)
        return 0;
    text = ts_node_text(ts, node, &text_len);
    if (!text)
        return 0;
    found = regexec(regex, text, 0, NULL, 0);
    if (negate)
        return found != 0;
    return found == 0;
}
#else
static int ts_match_regex(TSBufferState *ts, TSNode node,
                          uint32_t string_id, int negate)
{
    (void)ts;
    (void)node;
    (void)string_id;
    (void)negate;
    return 1;
}
#endif

static int ts_match_predicates(TSBufferState *ts, const TSQueryMatch *match)
{
    const TSQueryPredicateStep *steps;
    uint32_t step_count = 0, i = 0;

    if (match->id == ts->pred_match_id)
        return ts->pred_match_ok;

    ts->pred_match_id = match->id;
    ts->pred_match_ok = 1;

    steps = ts_query_predicates_for_pattern(ts->highlights,
                                            match->pattern_index,
                                            &step_count);
    while (i < step_count) {
        const char *name;
        uint32_t name_len;
        int is_match = 0, negate = 0, have_node = 0, have_regex = 0;
        TSNode node;
        uint32_t regex_id = 0;
        uint16_t j;

        if (steps[i].type != TSQueryPredicateStepTypeString)
            break;
        name = ts_query_string_value_for_id(ts->highlights, steps[i].value_id,
                                            &name_len);
        i++;
        if ((name_len == 7 && memcmp(name, "#match?", 7) == 0)
        ||  (name_len == 6 && memcmp(name, "match?", 6) == 0)) {
            is_match = 1;
        } else
        if ((name_len == 11 && memcmp(name, "#not-match?", 11) == 0)
        ||  (name_len == 10 && memcmp(name, "not-match?", 10) == 0)) {
            is_match = 1;
            negate = 1;
        }

        while (i < step_count
        &&     steps[i].type != TSQueryPredicateStepTypeDone) {
            if (steps[i].type == TSQueryPredicateStepTypeCapture) {
                uint32_t capture_id = steps[i].value_id;
                for (j = 0; j < match->capture_count; j++) {
                    if (match->captures[j].index == capture_id) {
                        node = match->captures[j].node;
                        have_node = 1;
                        break;
                    }
                }
            } else
            if (steps[i].type == TSQueryPredicateStepTypeString) {
                if (is_match && !have_regex) {
                    regex_id = steps[i].value_id;
                    have_regex = 1;
                }
            }
            i++;
        }
        if (i < step_count && steps[i].type == TSQueryPredicateStepTypeDone)
            i++;

        if (is_match) {
            if (!have_node || !have_regex)
                return ts->pred_match_ok = 0;
            if (!ts_match_regex(ts, node, regex_id, negate))
                return ts->pred_match_ok = 0;
        }
    }
    return ts->pred_match_ok;
}

static int ts_apply_line(TSBufferState *ts, QEColorizeContext *cp,
                         const char32_t *buf, int n, QETermStyle *sbuf)
{
    TSQueryMatch match;
    uint32_t capture_index;
    int char_start = 0;
    int byte_start = cp->offset;
    int line_end, i, *map;

    if (n <= 0)
        return 1;

    if (buf[0] == 0xFEFF)
        char_start = 1;

    if (n + 1 > ts->byte_map_size) {
        if (!qe_realloc_array(&ts->byte_map, n + 1))
            return 0;
        ts->byte_map_size = n + 1;
    }
    map = ts->byte_map;
    {
        int off = byte_start;
        for (i = char_start; i < n; i++) {
            map[i] = off;
            eb_nextc(cp->b, off, &off);
        }
        map[n] = off;
    }
    line_end = map[n];
    if (line_end <= byte_start)
        return 1;

    if (n + 1 > ts->style_prio_size) {
        if (!qe_realloc_array(&ts->style_prio, n + 1))
            return 0;
        ts->style_prio_size = n + 1;
    }
    memset(ts->style_prio, 0, (n + 1) * sizeof(int));

    if (!ts_query_cursor_set_byte_range(ts->cursor, byte_start, line_end))
        return 1;
    ts->pred_match_id = (uint32_t)-1;
    ts_query_cursor_exec(ts->cursor, ts->highlights, ts->root);

    while (ts_query_cursor_next_capture(ts->cursor, &match, &capture_index)) {
        TSQueryCapture capture = match.captures[capture_index];

        if (!ts_match_predicates(ts, &match))
            continue;
        const char *name;
        uint32_t name_len;
        char cap_name[128];
        QETermStyle style;
        int prio, start, end, ci, cj, k, len;

        name = ts_query_capture_name_for_id(ts->highlights, capture.index,
                                            &name_len);
        len = min_int((int)name_len, (int)sizeof(cap_name) - 1);
        memcpy(cap_name, name, len);
        cap_name[len] = '\0';
        ts_capture_style(cap_name, &style, &prio);
        if (!style)
            continue;

        start = (int)ts_node_start_byte(capture.node);
        end = (int)ts_node_end_byte(capture.node);
        if (start < byte_start)
            start = byte_start;
        if (end > line_end)
            end = line_end;
        if (start >= end)
            continue;

        ci = ts_lower_bound(map, char_start, n, start);
        cj = ts_lower_bound(map, char_start, n, end);
        for (k = ci; k < cj; k++) {
            if (prio >= ts->style_prio[k]) {
                sbuf[k] = style;
                ts->style_prio[k] = prio;
            }
        }
    }
    return 1;
}

static void ts_edit_callback(EditBuffer *b, void *opaque, int arg,
                             enum LogOperation op, int offset, int size)
{
    TSBufferState *ts = opaque;

    (void)b;
    (void)arg;
    (void)offset;
    (void)size;

    if (op == LOGOP_INSERT || op == LOGOP_DELETE || op == LOGOP_WRITE)
        ts->dirty = 1;
}

static int ts_ensure_tree(TSBufferState *ts)
{
    TSReadContext read_ctx;
    TSInput input;

    if (!ts->ready)
        return 0;
    if (ts->tree && !ts->dirty)
        return 1;

    if (ts->tree) {
        ts_tree_delete(ts->tree);
        ts->tree = NULL;
    }

    memset(&read_ctx, 0, sizeof(read_ctx));
    read_ctx.b = ts->base.b;
    input.payload = &read_ctx;
    input.read = ts_read;
    input.encoding = TSInputEncodingUTF8;

    ts->tree = ts_parser_parse(ts->parser, NULL, input);
    if (!ts->tree) {
        ts->ready = 0;
        return 0;
    }
    ts->root = ts_tree_root_node(ts->tree);
    ts->dirty = 0;
    return 1;
}

int treesitter_colorize_is_stateless(EditState *s)
{
    TSBufferState *ts;

    if (!s || !s->b || !s->mode || !s->mode->ts_grammar)
        return 0;
    ts = qe_get_buffer_mode_data(s->b, s->mode, NULL);
    return ts && ts->ready;
}

int treesitter_colorize_line(QEColorizeContext *cp,
                             const char32_t *buf, int n,
                             QETermStyle *sbuf, ModeDef *syn)
{
    TSBufferState *ts;

    /* Only modes set up by treesitter_setup_mode() store a TSBufferState in
       their buffer mode data.  Without this check the mode data of any other
       mode (shell, text, ...) would be cast to TSBufferState, and a garbage
       `parser` pointer would be passed to ts_parser_parse(). */
    if (!syn || !syn->ts_grammar || !syn->ts_symbol)
        return 0;
    if (!cp || !cp->s || !cp->b)
        return 0;
    ts = qe_get_buffer_mode_data(cp->b, syn, NULL);
    if (!ts || !ts->ready)
        return 0;
    if (!ts_ensure_tree(ts))
        return 0;
    return ts_apply_line(ts, cp, buf, n, sbuf);
}

#ifndef CONFIG_WIN32
static int treesitter_mode_init(EditState *s, EditBuffer *b, int flags)
{
    TSBufferState *ts;
    const char *grammar_path, *symbol_name, *query_path;
    const char *env;
    char grammar_buf[MAX_FILENAME_SIZE];
    TSLanguageFunc language_func;
    const TSLanguage *language;
    TSParser *parser = NULL;
    TSQuery *query = NULL;
    TSQueryCursor *cursor = NULL;
    void *handle = NULL;
    char *query_source = NULL;
    int query_size = 0;
    uint32_t abi_version, error_offset = 0;
    TSQueryError error_type = TSQueryErrorNone;

    (void)flags;

    if (!s || !b || !s->mode)
        return -1;
    ts = qe_get_buffer_mode_data(b, s->mode, NULL);
    if (!ts)
        return -1;
    if (ts->tried)
        return ts->ready ? 0 : -1;
    ts->tried = 1;

    if (!(b->flags & BF_UTF8) || b->eol_type == EOL_MAC)
        return -1;

    grammar_path = ts_grammar_path(s, grammar_buf, sizeof(grammar_buf));
    symbol_name = ts_grammar_symbol(s);
    query_path = (env = getenv("QE_TREESITTER_HIGHLIGHTS")) && *env
               ? env : s->mode->ts_highlight_query;

    if (!grammar_path || !symbol_name || !query_path)
        return -1;

    handle = dlopen(grammar_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle)
        return -1;

    language_func = (TSLanguageFunc)dlsym(handle, symbol_name);
    if (!language_func)
        goto fail;

    language = language_func();
    abi_version = ts_language_abi_version(language);
    if (abi_version < TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION
    ||  abi_version > TREE_SITTER_LANGUAGE_VERSION)
        goto fail;

    parser = ts_parser_new();
    if (!parser || !ts_parser_set_language(parser, language))
        goto fail;

    if (ts_load_query_source(s->qs, query_path, &query_source, &query_size) < 0)
        goto fail;

    query = ts_query_new(language, query_source, query_size,
                         &error_offset, &error_type);
    if (!query)
        goto fail;

    ts->regex_count = ts_query_string_count(query);
#ifndef CONFIG_WIN32
    if (ts->regex_count > 0) {
        ts->regex_cache = qe_mallocz_array(regex_t, ts->regex_count);
        ts->regex_valid = qe_mallocz_array(int, ts->regex_count);
        ts->regex_tried = qe_mallocz_array(int, ts->regex_count);
        if (!ts->regex_cache || !ts->regex_valid || !ts->regex_tried)
            goto fail;
    }
#endif

    cursor = ts_query_cursor_new();
    if (!cursor)
        goto fail;

    ts->parser = parser;
    ts->tree = NULL;
    ts->highlights = query;
    ts->cursor = cursor;
    ts->language = language;
    ts->grammar_handle = handle;
    ts->dirty = 1;
    ts->ready = 1;
    ts->pred_match_id = (uint32_t)-1;
    eb_add_callback(b, ts_edit_callback, ts, 0);
    qe_free(&query_source);
    return 0;

fail:
    qe_free(&query_source);
#ifndef CONFIG_WIN32
    if (ts->regex_cache && ts->regex_valid) {
        uint32_t i;
        for (i = 0; i < ts->regex_count; i++) {
            if (ts->regex_valid[i])
                regfree(&ts->regex_cache[i]);
        }
    }
    qe_free(&ts->regex_cache);
    qe_free(&ts->regex_valid);
    qe_free(&ts->regex_tried);
#endif
    ts->regex_count = 0;
    if (cursor)
        ts_query_cursor_delete(cursor);
    if (query)
        ts_query_delete(query);
    if (parser)
        ts_parser_delete(parser);
    if (handle)
        dlclose(handle);
    return -1;
}
#else
static int treesitter_mode_init(EditState *s, EditBuffer *b, int flags)
{
    (void)s;
    (void)b;
    (void)flags;
    return -1;
}
#endif

static void treesitter_mode_free(EditBuffer *b, void *state)
{
    TSBufferState *ts = state;

    if (!ts)
        return;
    eb_free_callback(b, ts_edit_callback, ts);
    if (ts->cursor)
        ts_query_cursor_delete(ts->cursor);
    if (ts->highlights)
        ts_query_delete(ts->highlights);
    if (ts->tree)
        ts_tree_delete(ts->tree);
    if (ts->parser)
        ts_parser_delete(ts->parser);
#ifndef CONFIG_WIN32
    if (ts->grammar_handle)
        dlclose(ts->grammar_handle);
    if (ts->regex_cache && ts->regex_valid) {
        uint32_t i;
        for (i = 0; i < ts->regex_count; i++) {
            if (ts->regex_valid[i])
                regfree(&ts->regex_cache[i]);
        }
    }
    qe_free(&ts->regex_cache);
    qe_free(&ts->regex_valid);
    qe_free(&ts->regex_tried);
#endif
    qe_free(&ts->pred_text);
    qe_free(&ts->byte_map);
    qe_free(&ts->style_prio);
}

void treesitter_setup_mode(ModeDef *mode)
{
    if (!mode || !mode->ts_grammar || !mode->ts_symbol
    ||  !mode->ts_highlight_query)
        return;
    mode->buffer_instance_size = sizeof(TSBufferState);
    mode->mode_init = treesitter_mode_init;
    mode->mode_free = treesitter_mode_free;
}

static void do_tree_sitter_dump(EditState *s)
{
#ifndef CONFIG_WIN32
    char grammar_buf[MAX_FILENAME_SIZE];
    const char *grammar_path = ts_grammar_path(s, grammar_buf, sizeof(grammar_buf));
    const char *symbol_name = ts_grammar_symbol(s);
    TSLanguageFunc language_func;
    TSParser *parser = NULL;
    TSTree *tree = NULL;
    TSNode root;
    TSInput input;
    TSReadContext read_ctx;
    EditBuffer *report;
    void *handle = NULL;
    const TSLanguage *language;
    uint32_t abi_version;
    uint32_t i, nb_children;
    long node_count = 0, error_count = 0;
    const char *error = NULL;

    if (!(s->b->flags & BF_UTF8)) {
        put_error(s, "tree-sitter: buffer charset is not UTF-8");
        return;
    }

    handle = dlopen(grammar_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        put_error(s, "tree-sitter: cannot load %s: %s (install it in "
                  "~/.qe/tree-sitter or set QE_TREESITTER_GRAMMAR)",
                  grammar_path, dlerror());
        return;
    }
    language_func = (TSLanguageFunc)dlsym(handle, symbol_name);
    if (!language_func) {
        put_error(s, "tree-sitter: no symbol %s in %s: %s",
                  symbol_name, grammar_path, dlerror());
        goto done;
    }
    language = language_func();
    abi_version = ts_language_abi_version(language);
    if (abi_version < TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION
    ||  abi_version > TREE_SITTER_LANGUAGE_VERSION) {
        put_error(s, "tree-sitter: grammar ABI %u, runtime expects %u..%u",
                  abi_version, TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION,
                  TREE_SITTER_LANGUAGE_VERSION);
        goto done;
    }

    parser = ts_parser_new();
    if (!parser) {
        error = "cannot allocate parser";
        goto done;
    }
    if (!ts_parser_set_language(parser, language)) {
        error = "incompatible grammar language";
        goto done;
    }

    memset(&read_ctx, 0, sizeof(read_ctx));
    read_ctx.b = s->b;
    input.payload = &read_ctx;
    input.read = ts_read;
    input.encoding = TSInputEncodingUTF8;

    tree = ts_parser_parse(parser, NULL, input);
    if (!tree) {
        error = "parse failed";
        goto done;
    }

    root = ts_tree_root_node(tree);
    ts_count_nodes(root, 0, &node_count, &error_count);

    report = new_help_buffer(s);
    if (report) {
        eb_printf(report, "Tree-sitter parse\n\n");
        eb_printf(report, "Grammar:   %s\n", grammar_path);
        eb_printf(report, "Language:  %s\n", symbol_name);
        eb_printf(report, "ABI:       %u (runtime %u..%u)\n",
                  abi_version, TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION,
                  TREE_SITTER_LANGUAGE_VERSION);
        eb_printf(report, "Buffer:    %s\n",
                  *s->b->filename ? s->b->filename : s->b->name);
        eb_printf(report, "Size:      %d bytes\n", s->b->total_size);
        eb_printf(report, "Charset:   %s\n", s->b->charset->name);
        eb_printf(report, "Root:      %s [%u..%u]%s\n",
                  ts_node_type(root), ts_node_start_byte(root),
                  ts_node_end_byte(root),
                  ts_node_has_error(root) ? " (has errors)" : "");
        eb_printf(report, "Nodes:     %ld\n", node_count);
        eb_printf(report, "Errors:    %ld\n", error_count);
        eb_printf(report, "Coverage:  %s\n",
                  ts_node_end_byte(root) == (uint32_t)s->b->total_size
                  ? "complete" : "incomplete");
        eb_printf(report, "\nTop-level children:\n");
        nb_children = ts_node_child_count(root);
        for (i = 0; i < nb_children && i < 32; i++) {
            TSNode child = ts_node_child(root, i);
            eb_printf(report, "  %-28s [%u..%u]%s\n",
                      ts_node_type(child), ts_node_start_byte(child),
                      ts_node_end_byte(child),
                      ts_node_is_named(child) ? "" : " (anon)");
        }
        if (nb_children > 32)
            eb_printf(report, "  ... %u more\n", nb_children - 32);
        show_popup(s, report, "Tree-sitter Parse");
    }
    put_status(s, "tree-sitter: %ld nodes, %ld errors, root %s [%u..%u]",
               node_count, error_count, ts_node_type(root),
               ts_node_start_byte(root), ts_node_end_byte(root));

done:
    if (tree)
        ts_tree_delete(tree);
    if (parser)
        ts_parser_delete(parser);
    if (handle)
        dlclose(handle);
    if (error)
        put_error(s, "tree-sitter: %s", error);
#else
    put_error(s, "tree-sitter: not supported on this platform");
#endif
}

static void ts_normalize_language(char *name, int size)
{
    if (strequal(name, "golang"))
        pstrcpy(name, size, "go");
    else
    if (strequal(name, "c++") || strequal(name, "cxx"))
        pstrcpy(name, size, "cpp");
    else
    if (strequal(name, "c#") || strequal(name, "csharp"))
        pstrcpy(name, size, "c-sharp");
    else
    if (strequal(name, "js"))
        pstrcpy(name, size, "javascript");
    else
    if (strequal(name, "py"))
        pstrcpy(name, size, "python");
    else
    if (strequal(name, "rb"))
        pstrcpy(name, size, "ruby");
    else
    if (strequal(name, "rs"))
        pstrcpy(name, size, "rust");
    else
    if (strequal(name, "sh") || strequal(name, "shell"))
        pstrcpy(name, size, "bash");
}

static void do_tree_sitter_load(EditState *s, const char *language)
{
    char name[64], symbol[64], grammar[MAX_FILENAME_SIZE];
    char query[MAX_FILENAME_SIZE];
    ModeDef *mode = s->mode;
    TSBufferState *ts;
    int i, len;

    if (!language || !*language) {
        put_error(s, "tree-sitter: no language specified");
        return;
    }

    /* trim leading and trailing blanks and lowercase the language name */
    while (*language == ' ' || *language == '\t')
        language++;
    len = strlen(language);
    while (len > 0 && (language[len - 1] == ' ' || language[len - 1] == '\t'))
        len--;
    if (len <= 0 || len >= (int)sizeof(name)) {
        put_error(s, "tree-sitter: invalid language name");
        return;
    }
    memcpy(name, language, len);
    name[len] = '\0';
    qe_strtolower(name, sizeof(name), name);
    ts_normalize_language(name, sizeof(name));

    len = snprintf(symbol, sizeof(symbol), "tree_sitter_");
    for (i = 0; name[i] && len < (int)sizeof(symbol) - 1; i++)
        symbol[len++] = name[i] == '-' ? '_' : name[i];
    symbol[len] = '\0';

    snprintf(grammar, sizeof(grammar), "libtree-sitter-%s.so", name);
    snprintf(query, sizeof(query), "tree-sitter/queries/%s/highlights.scm",
             name);

    mode->ts_grammar = qe_strdup(grammar);
    mode->ts_symbol = qe_strdup(symbol);
    mode->ts_highlight_query = qe_strdup(query);
    treesitter_setup_mode(mode);

    ts = qe_get_buffer_mode_data(s->b, mode, NULL);
    if (ts)
        qe_free_mode_data((QEModeData *)ts);

    if (!qe_get_buffer_mode_data(s->b, mode, NULL)
    &&  !qe_create_buffer_mode_data(s->b, mode)) {
        put_error(s, "tree-sitter: cannot allocate mode data");
        return;
    }
    if (mode->mode_init && mode->mode_init(s, s->b, 0) < 0) {
        put_error(s, "tree-sitter: cannot load grammar or query for '%s' "
                  "(run tools/tree-sitter-install %s, or set "
                  "QE_TREESITTER_GRAMMAR)", name, name);
        return;
    }

    set_colorize_mode(s, mode);
    s->qs->complete_refresh = 1;
    do_refresh(s);
    put_status(s, "tree-sitter: %s highlighting enabled for %s",
               name, mode->name);
}

#if defined(CONFIG_ALL_MODES) && !defined(CONFIG_WIN32)
static int ts_valid_language_name(const char *name)
{
    const unsigned char *p = (const unsigned char *)name;

    if (!*p)
        return 0;
    for (; *p; p++) {
        if (!qe_isalnum_(*p) && *p != '-' && *p != '_' && *p != '.')
            return 0;
    }
    return 1;
}

static const char *ts_install_script(char *buf, int size)
{
    static const char * const candidates[] = {
        "./tools/tree-sitter-install",
        "./bin/tree-sitter-install",
        CONFIG_QE_PREFIX "/bin/tree-sitter-install",
    };
    char cwd[MAX_FILENAME_SIZE];
    size_t i;

    for (i = 0; i < countof(candidates); i++) {
        const char *path = candidates[i];

        if (strstart(path, "./", &path)) {
            get_curdir(cwd, sizeof(cwd));
            snprintf(buf, size, "%s/%s", cwd, path);
        } else {
            pstrcpy(buf, size, path);
        }
        if (access(buf, X_OK) == 0)
            return buf;
    }
    return "tree-sitter-install";
}

static void do_tree_sitter_install(EditState *s, const char *language)
{
    char name[64], script[MAX_FILENAME_SIZE], cmd[MAX_FILENAME_SIZE];
    const char *installer;
    int i, len;

    if (!language || !*language) {
        put_error(s, "tree-sitter: no language specified");
        return;
    }
    while (*language == ' ' || *language == '\t')
        language++;
    len = strlen(language);
    while (len > 0 && (language[len - 1] == ' ' || language[len - 1] == '\t'))
        len--;
    if (len <= 0 || len >= (int)sizeof(name)) {
        put_error(s, "tree-sitter: invalid language name");
        return;
    }
    memcpy(name, language, len);
    name[len] = '\0';
    qe_strtolower(name, sizeof(name), name);
    ts_normalize_language(name, sizeof(name));

    if (!ts_valid_language_name(name)) {
        put_error(s, "tree-sitter: invalid language name '%s'", name);
        return;
    }

    installer = ts_install_script(script, sizeof(script));
    snprintf(cmd, sizeof(cmd), "%s %s", installer, name);
    put_status(s, "tree-sitter: installing grammar '%s'...", name);
    qe_run_shell_command(s, cmd);
}
#endif

static const CmdDef treesitter_commands[] = {
    CMD2( "tree-sitter-dump", "",
          "Parse the current buffer with tree-sitter and show the syntax tree",
          do_tree_sitter_dump, ES, "")
    CMD2( "tree-sitter-parse", "",
          "Parse the current buffer with tree-sitter and show the syntax tree",
          do_tree_sitter_dump, ES, "")
    CMD2( "tree-sitter-load", "",
          "Load tree-sitter highlighting for the current mode",
          do_tree_sitter_load, ESs,
          "s{Tree-sitter language: }")
#if defined(CONFIG_ALL_MODES) && !defined(CONFIG_WIN32)
    CMD2( "tree-sitter-install", "",
          "Build and install a tree-sitter grammar in ~/.qe/tree-sitter",
          do_tree_sitter_install, ESs,
          "s{Tree-sitter language: }")
#endif
};

static int treesitter_init(QEmacsState *qs)
{
    qe_register_commands(qs, NULL, treesitter_commands,
                         countof(treesitter_commands));
    return 0;
}

qe_module_init(treesitter_init);
