#ifdef STYLE_DEF

    /* root style, must be complete -- Dracula #f8f8f2 on transparent */
    STYLE_DEF(QE_STYLE_DEFAULT, "default",
              QERGB(0xf8, 0xf8, 0xf2), COLOR_TRANSPARENT, QE_FONT_FAMILY_FIXED, 12)

    /* system styles */
    STYLE_DEF(QE_STYLE_WINDOW, "window", /* default */
              COLOR_DEFAULT, COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_WINDOW_INACTIVE, "window-inactive", /* same */
              COLOR_DEFAULT, COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_MODE_LINE, "mode-line", /* white on #44475a */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0x44, 0x47, 0x5a), 0, 0)
    STYLE_DEF(QE_STYLE_MODE_LINE_INACTIVE, "mode-line-inactive", /* muted on #44475a */
              QERGB(0x62, 0x72, 0xa4), QERGB(0x44, 0x47, 0x5a), 0, 0)
    STYLE_DEF(QE_STYLE_WINDOW_BORDER, "window-border", /* white on #44475a */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0x44, 0x47, 0x5a), 0, 0)
    STYLE_DEF(QE_STYLE_WINDOW_BORDER_INACTIVE, "window-border-inactive", /* muted */
              QERGB(0x62, 0x72, 0xa4), QERGB(0x28, 0x2a, 0x36), 0, 0)
    STYLE_DEF(QE_STYLE_MINIBUF, "minibuf", /* green */
              QERGB(0x50, 0xfa, 0x7b), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_STATUS, "status", /* green */
              QERGB(0x50, 0xfa, 0x7b), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_GUTTER, "gutter", /* #6272a4 on transparent */
              QERGB(0x62, 0x72, 0xa4), COLOR_TRANSPARENT, 0, 0)

    /* default style for HTML/CSS2 pages */
    STYLE_DEF(QE_STYLE_CSS_DEFAULT, "css-default", /* black on grey74 */
              QERGB(0x00, 0x00, 0x00), QERGB(0xbb, 0xbb, 0xbb), QE_FONT_FAMILY_SERIF, 12)

    /* coloring styles */
    STYLE_DEF(QE_STYLE_HIGHLIGHT, "highlight", /* white on #44475a */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0x44, 0x47, 0x5a), 0, 0)
    STYLE_DEF(QE_STYLE_SELECTION, "selection", /* white on #44475a */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0x44, 0x47, 0x5a), 0, 0)
    STYLE_DEF(QE_STYLE_ERROR_LOCATION, "error-location", /* bright-white */
              QERGB(0xff, 0xff, 0xff), COLOR_TRANSPARENT, QE_FONT_STYLE_BOLD, 0)

    /* Generic syntax coloring styles */
    STYLE_DEF(QE_STYLE_COMMENT, "comment", /* #6272a4 */
              QERGB(0x62, 0x72, 0xa4), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_PREPROCESS, "preprocess", /* #ff79c6 */
              QERGB(0xff, 0x79, 0xc6), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_STRING, "string", /* #f1fa8c */
              QERGB(0xf1, 0xfa, 0x8c), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_STRING_Q, "string-q", /* #f1fa8c */
              QERGB(0xf1, 0xfa, 0x8c), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_KEYWORD, "keyword", /* #ff79c6 */
              QERGB(0xff, 0x79, 0xc6), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_NUMBER, "number", /* #bd93f9 */
              QERGB(0xbd, 0x93, 0xf9), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_FUNCTION, "function", /* #50fa7b */
              QERGB(0x50, 0xfa, 0x7b), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_VARIABLE, "variable", /* #f8f8f2 */
              QERGB(0xf8, 0xf8, 0xf2), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_TYPE, "type", /* #8be9fd */
              QERGB(0x8b, 0xe9, 0xfd), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_TAG, "tag", /* #ff79c6 */
              QERGB(0xff, 0x79, 0xc6), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_CSS, "css", /* #8be9fd */
              QERGB(0x8b, 0xe9, 0xfd), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_ERROR, "error", /* #ff5555 */
              QERGB(0xff, 0x55, 0x55), COLOR_TRANSPARENT, 0, 0)

    /* popup / region styles */
    STYLE_DEF(QE_STYLE_REGION_HILITE, "region-hilite", /* bg on #8be9fd */
              QERGB(0x28, 0x2a, 0x36), QERGB(0x8b, 0xe9, 0xfd), 0, 0)
    STYLE_DEF(QE_STYLE_SEARCH_HILITE, "search-hilite", /* white on #6272a4 */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0x62, 0x72, 0xa4), 0, 0)
    STYLE_DEF(QE_STYLE_SEARCH_MATCH, "search-match", /* bg on #f1fa8c */
              QERGB(0x28, 0x2a, 0x36), QERGB(0xf1, 0xfa, 0x8c), 0, 0)
    STYLE_DEF(QE_STYLE_SEARCH_J, "search-j", /* black on red */
              QERGB(0x00, 0x00, 0x00), QERGB(0xff, 0x55, 0x55), 0, 0)

    STYLE_DEF(QE_STYLE_BLANK_HILITE, "blank-hilite", /* white on #ff5555 */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0xff, 0x55, 0x55), 0, 0)

    /* shell windows */
    STYLE_DEF(QE_STYLE_SHELL, "shell", /* foreground */
              QERGB(0xf8, 0xf8, 0xf2), COLOR_TRANSPARENT, 0, 0)

    /* diff/patch styles */
    STYLE_DEF(QE_STYLE_DIFF_HEAD, "diff-head", /* bold orange */
              QERGB(0xff, 0xb8, 0x6c), COLOR_TRANSPARENT, QE_FONT_STYLE_BOLD, 0)
    STYLE_DEF(QE_STYLE_DIFF_MARK, "diff-mark", /* bold white on #44475a */
              QERGB(0xf8, 0xf8, 0xf2), QERGB(0x44, 0x47, 0x5a), QE_FONT_STYLE_BOLD, 0)
    STYLE_DEF(QE_STYLE_DIFF_OLD, "diff-old", /* default on dark red */
              COLOR_TRANSPARENT, QERGB(0x40, 0x00, 0x00), 0, 0)
    STYLE_DEF(QE_STYLE_DIFF_NEW, "diff-new", /* default on dark green */
              COLOR_TRANSPARENT, QERGB(0x00, 0x40, 0x00), 0, 0)

    /* HTML coloring styles */
    STYLE_DEF(QE_STYLE_HTML_COMMENT, "html-comment", /* #6272a4 */
              QERGB(0x62, 0x72, 0xa4), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_HTML_STRING, "html-string", /* #f1fa8c */
              QERGB(0xf1, 0xfa, 0x8c), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_HTML_ENTITY, "html-entity", /* #bd93f9 */
              QERGB(0xbd, 0x93, 0xf9), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_HTML_TAG, "html-tag", /* #ff79c6 */
              QERGB(0xff, 0x79, 0xc6), COLOR_TRANSPARENT, 0, 0)

    /* dired coloring styles */
    STYLE_DEF(QE_STYLE_DIRED_DEFAULT, "dired-default", /* default */
              COLOR_DEFAULT, COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_DIRED_HEADER, "dired-header", /* #ffb86c */
              QERGB(0xff, 0xb8, 0x6c), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_DIRED_DIRECTORY, "dired-directory", /* #8be9fd */
              QERGB(0x8b, 0xe9, 0xfd), COLOR_TRANSPARENT, 0, 0)
    STYLE_DEF(QE_STYLE_DIRED_FILENAME, "dired-file", /* #f8f8f2 */
              QERGB(0xf8, 0xf8, 0xf2), COLOR_TRANSPARENT, 0, 0)

#endif
