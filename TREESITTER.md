# Tree-sitter support

QEmacs can optionally use tree-sitter for syntax parsing.  The first
stage is a proof of concept that parses the current buffer and reports
basic syntax tree information.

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

Then run:

```text
M-x tree-sitter-dump
```

The command displays the grammar ABI, root node, byte range, node count,
error count, buffer coverage and the first top-level children.

The grammar symbol defaults to `tree_sitter_racket`.  For another
grammar, set `QE_TREESITTER_SYMBOL` accordingly.
