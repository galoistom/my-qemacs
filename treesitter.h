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

#ifndef QE_TREESITTER_H
#define QE_TREESITTER_H

#include "qe.h"

#ifdef CONFIG_TREESITTER

/* Install tree-sitter callbacks for a syntax mode.  The mode must have
 * `ts_grammar`, `ts_symbol` and `ts_highlight_query` set. */
void treesitter_setup_mode(ModeDef *mode);

/* Return true if the current window uses a stateless tree-sitter
 * colorizer, in which case line-by-line colorize state propagation can
 * be skipped. */
int treesitter_colorize_is_stateless(EditState *s);

/* Try to colorize a line with tree-sitter.  Return true if the line was
 * handled, false to let the regular mode colorizer run. */
int treesitter_colorize_line(QEColorizeContext *cp,
                             const char32_t *buf, int n,
                             QETermStyle *sbuf, ModeDef *syn);

#endif /* CONFIG_TREESITTER */
#endif /* QE_TREESITTER_H */
