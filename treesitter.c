/*
 * Tree-sitter support for QEmacs.
 *
 * This is the initial proof of concept: it parses the current buffer with
 * a dynamically loaded tree-sitter grammar and reports basic tree
 * statistics.  Highlighting, incremental parsing and indentation will be
 * added in later phases.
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

#include <tree_sitter/api.h>

#ifndef CONFIG_WIN32
#include <dlfcn.h>
#endif

typedef const TSLanguage *(*TSLanguageFunc)(void);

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

static const char *ts_grammar_path(void)
{
    const char *path = getenv("QE_TREESITTER_GRAMMAR");
    return (path && *path) ? path : "libtree-sitter-racket.so";
}

static const char *ts_grammar_symbol(void)
{
    const char *symbol = getenv("QE_TREESITTER_SYMBOL");
    return (symbol && *symbol) ? symbol : "tree_sitter_racket";
}

static void do_tree_sitter_dump(EditState *s)
{
#ifndef CONFIG_WIN32
    const char *grammar_path = ts_grammar_path();
    const char *symbol_name = ts_grammar_symbol();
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
        put_error(s, "tree-sitter: cannot load %s: %s",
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

static const CmdDef treesitter_commands[] = {
    CMD2( "tree-sitter-dump", "",
          "Parse the current buffer with tree-sitter and show the syntax tree",
          do_tree_sitter_dump, ES, "")
    CMD2( "tree-sitter-parse", "",
          "Parse the current buffer with tree-sitter and show the syntax tree",
          do_tree_sitter_dump, ES, "")
};

static int treesitter_init(QEmacsState *qs)
{
    qe_register_commands(qs, NULL, treesitter_commands,
                         countof(treesitter_commands));
    return 0;
}

qe_module_init(treesitter_init);
