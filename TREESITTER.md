# Tree-sitter support

QEmacs can optionally use tree-sitter for syntax parsing and
highlighting.

## Phase 1: Racket highlighting

When built with tree-sitter support, the Racket mode uses the
`tree-sitter-racket` grammar and its `highlights.scm` query if both are
available.  The regular Racket colorizer is used as a fallback when the
grammar or query cannot be loaded.

The gutter/line-number and other editor features are independent of
tree-sitter.

## Build

The tree-sitter runtime is detected by `configure`:

```sh
./configure --enable-treesitter
make
```

Use `--disable-treesitter` to build without it.  The tiny `tqe` build
does not include tree-sitter support.

## Racket grammar

Build a shared grammar library, for example:

```sh
git clone --depth 1 https://github.com/6cdh/tree-sitter-racket.git
cd tree-sitter-racket
clang -shared -fPIC -O2 -I src \
    -o /tmp/libtree-sitter-racket.so \
    src/parser.c src/scanner.c
```

Run QEmacs with the grammar path:

```sh
QE_TREESITTER_GRAMMAR=/tmp/libtree-sitter-racket.so ./qe file.rkt
```

Racket highlighting is enabled automatically when the grammar and
`tree-sitter/queries/racket/highlights.scm` are found.  The query path
can be overridden with `QE_TREESITTER_HIGHLIGHTS`.

For a diagnostic parse, run:

```text
M-x tree-sitter-dump
```

The command displays the grammar ABI, root node, byte range, node count,
error count, buffer coverage and the first top-level children.

The grammar symbol defaults to `tree_sitter_racket`.  For another
grammar, set `QE_TREESITTER_SYMBOL` accordingly.

## Phase 1 limitations

- Only UTF-8 buffers with Unix or DOS line endings are supported.
  Other buffers fall back to the regular QEmacs colorizer.
- `#match?` query predicates are evaluated by QEmacs with the POSIX
  regex API on Unix.  Other predicates are ignored for now.
- The buffer is reparsed in full after edits.  Incremental parsing with
  `ts_tree_edit()` is planned for Phase 2.
- Grammar loading is still controlled by environment variables; a
  proper configuration interface is planned for Phase 3.
