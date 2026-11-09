# Tree-sitter support

QEmacs can optionally use tree-sitter for syntax parsing and
highlighting.

## Phase 1: syntax highlighting

When built with tree-sitter support, the following modes use a
tree-sitter grammar and `highlights.scm` query when both are available:

- Racket
- C
- Go
- Python
- Rust

The regular mode colorizer is used as a fallback when the grammar or
query cannot be loaded.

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

## Installing a grammar

The helper script installs a grammar and its highlight query under
`~/.qe/tree-sitter`:

```sh
tools/tree-sitter-install c
tools/tree-sitter-install go
tools/tree-sitter-install python
tools/tree-sitter-install racket
tools/tree-sitter-install rust
```

It requires `git` and a C compiler.  Use `--repo`, `--symbol` and
`--query` for grammars that are not in the built-in list.  After
installation, `M-x tree-sitter-load RET c` enables the grammar for the
current mode.  This changes the mode mapping, so it affects all buffers
using that mode.  Modes with built-in mappings (C, Python, Racket,
Rust) use their grammar automatically.

## Racket grammar

Build a shared grammar library manually, for example:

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

## Grammar lookup

Grammar shared libraries are searched in this order:

1. `QE_TREESITTER_GRAMMAR` environment variable
2. `~/.qe/tree-sitter/`
3. the `QEPATH` resource path
4. the current directory
5. the system dynamic loader path

For the built-in modes, the default names are:

```text
libtree-sitter-c.so       -> tree_sitter_c
libtree-sitter-go.so      -> tree_sitter_go
libtree-sitter-python.so  -> tree_sitter_python
libtree-sitter-racket.so  -> tree_sitter_racket
libtree-sitter-rust.so    -> tree_sitter_rust
```

The corresponding queries are installed under
`$(datadir)/qe/tree-sitter/queries/<language>/highlights.scm` or can be
placed in `~/.qe/tree-sitter/queries/<language>/highlights.scm`.

## Phase 1 limitations

- Only UTF-8 buffers with Unix or DOS line endings are supported.
  Other buffers fall back to the regular QEmacs colorizer.
- `#match?` query predicates are evaluated by QEmacs with the POSIX
  regex API on Unix.  Other predicates are ignored for now.
- The buffer is reparsed in full after edits.  Incremental parsing with
  `ts_tree_edit()` is planned for Phase 2.
- Grammar installation is still file-based (`~/.qe/tree-sitter` or
  `QEPATH`); an installer command is planned for a later phase.
