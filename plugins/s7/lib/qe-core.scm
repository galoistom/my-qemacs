;;; qe-core.scm --- QEmacs Scheme standard library (L3)
;;;
;;; Copyright (c) 2026 QEmacs contributors.  BSD-0, like the rest of QEmacs.
;;;
;;; This file is loaded automatically by the s7 bridge when s7 is
;;; initialised (variable `s7-auto-load-core', default 1) and it is installed
;;; as ~/.qe/qe-core.scm by `make install-s7-plugin'.  It is written for a
;;; plain s7 11.9: no syntax-rules (s7 has none), no `filter'/`keep'/`remove'
;;; (s7 11.9 does not define them), and it never redefines an s7 or R5RS
;;; name: `car', `list', `error', `read', `write', `delete', `load', ...
;;; keep their original meaning.
;;;
;;; Content
;;;   1. helpers for the macros below (reserved prefix: qe-core-)
;;;   2. control macros: save-excursion, with-current-buffer,
;;;      define-command, when-mode
;;;   3. configuration DSL: global-set-key, local-set-key, get-var, set-var!,
;;;      set-style!, define-color!, add-hook!, remove-hook!
;;;   4. conflict free short aliases for the qe-* C primitives
;;;
;;; Everything here prints nothing: loading the file must leave the tty and
;;; the *messages* buffer untouched.  Re-loading it is harmless (the
;;; definitions are simply made again).
;;;
;;; Reference: S7_SCHEME.md.

(define qe-core-version "1.0.0")

;;; ---------------------------------------------------------------------
;;; 1. Helpers
;;; ---------------------------------------------------------------------

;; QEmacs names (variables, modes, styles, hooks) are C strings, so every
;; DSL function below accepts a symbol as a convenience and converts it.
;; Symbols are passed through unchanged where the C side already accepts
;; both ("qe-bind", "qe-define-command", the hook primitives).
(define (qe-core->string x)
  (cond ((string? x) x)
        ((symbol? x) (symbol->string x))
        (else (object->string x))))

;; s7's sharp syntax `#:spec' is a sharp constant, not a symbol: this build
;; disables the deprecated Guile compatibility reader, so `#:spec' reads as
;; an opaque object that prints as "#:spec" and must never be evaluated.
;; `:spec' (a keyword symbol) is accepted as well.
(define (qe-core-directive? x)
  (and (not (symbol? x))
       (let ((s (object->string x)))
         (and (> (string-length s) 2) (string=? (substring s 0 2) "#:")))))

(define (qe-core-directive-key x)
  (if (symbol? x)
      (let ((s (symbol->string x)))
        (and (> (string-length s) 1)
             (char=? (string-ref s 0) #\:)
             (substring s 1 (string-length s))))
      (let ((s (object->string x)))
        (and (> (string-length s) 2)
             (string=? (substring s 0 2) "#:")
             (substring s 2 (string-length s))))))

;; Restore the (buffer, point, mark) triple captured by save-excursion.
;; qe-switch-buffer is the only way to move the window back, so the window
;; follows the buffer; if the buffer has been killed in the meantime the
;; point/mark are left alone (there is nothing sensible to restore them to).
(define (qe-core-restore-excursion buffer point mark)
  (if (not (equal? (qe-buffer-name) buffer))
      (qe-switch-buffer buffer))
  (if (equal? (qe-buffer-name) buffer)
      (begin
        (qe-set-mark mark)
        (qe-goto-char point)))
  #t)

;; Split the optional part of a define-command body into
;; (doc spec keys mode body-forms).  Directives may come in any order after
;; the optional doc string; everything from the first ordinary form on is
;; the body.
(define (qe-core-command-parts rest)
  (let loop ((r rest) (doc #f) (spec #f) (keys #f) (mode #f))
    (cond ((null? r)
           (list doc spec keys mode '()))
          ((and (not doc) (string? (car r)))
           (loop (cdr r) (car r) spec keys mode))
          ((qe-core-directive? (car r))
           (let ((key (qe-core-directive-key (car r))))
             (if (null? (cdr r))
                 (error 'define-command
                        (string-append "missing value after #:" key)))
             (let ((val (car (cdr r))))
               (cond ((equal? key "spec") (loop (cdr (cdr r)) doc val keys mode))
                     ((equal? key "keys") (loop (cdr (cdr r)) doc spec val mode))
                     ((equal? key "mode") (loop (cdr (cdr r)) doc spec keys val))
                     (else
                      (error 'define-command
                             (string-append "unknown directive #:" key)))))))
          (else (list doc spec keys mode r)))))

;;; ---------------------------------------------------------------------
;;; 2. Control macros
;;;
;;; s7 has no syntax-rules: these are `define-macro' (Common Lisp style,
;;; unhygienic) macros.  Fresh names are produced with gensym, so the
;;; expansions cannot capture the user's variables.
;;; ---------------------------------------------------------------------

;; (save-excursion body ...)
;; Evaluate BODY and restore the current buffer, point and mark afterwards,
;; both on normal completion and when BODY raises an error (dynamic-wind).
(define-macro (save-excursion . body)
  (let ((buffer (gensym)) (point (gensym)) (mark (gensym)))
    `(let ((,buffer (qe-buffer-name))
           (,point (qe-point))
           (,mark (qe-mark)))
       (dynamic-wind
           (lambda () #f)
           (lambda () ,@body)
           (lambda ()
             (qe-core-restore-excursion ,buffer ,point ,mark))))))

;; (with-current-buffer buffer-name body ...)
;; Run BODY with BUFFER-NAME as the current buffer, created if needed.
;; This is (qe-with-buffer NAME thunk): the previous window, buffer, point
;; and mode are restored even when BODY raises; in that case the error is
;; reported in *errors* and the whole form returns #f.
(define-macro (with-current-buffer name . body)
  `(qe-with-buffer (qe-core->string ,name) (lambda () ,@body)))

;; (define-command (name arg ...) [doc] [#:spec s] [#:keys k] [#:mode m]
;;                  body ...)
;;
;; Define the procedure NAME and register it as the QEmacs command of the
;; same name:
;;
;;   (define-command (insert-date)
;;     "Insert the ISO date at point"     ; doc string, optional
;;     #:spec ""                          ; interactive arguments, optional
;;     #:keys "C-c d"                     ; global key binding, optional
;;     (insert "2026-12-01"))
;;
;; The argument letters of #:spec are the ones of qe-define-command
;; ("n N p P q s d m e z k", with the optional '*' and '#' prefixes) and the
;; procedure receives one argument per letter.  Redefining a command updates
;; it in place, so key bindings and M-x keep working.  Because NAME really is
;; a Scheme procedure, it can also be used as a hook callback or called from
;; another command.
(define-macro (define-command signature . rest)
  (if (not (and (pair? signature) (symbol? (car signature))))
      (error 'define-command
             "expected (define-command (name arg ...) body ...)"))
  (let* ((name (car signature))
         (parts (qe-core-command-parts rest))
         (doc (list-ref parts 0))
         (spec (list-ref parts 1))
         (keys (list-ref parts 2))
         (mode (list-ref parts 3))
         (body (list-ref parts 4)))
    `(begin
       (define ,signature ,@body)
       (qe-define-command
        ,(symbol->string name)
        ,name
        ,(if doc doc #f)
        ,(if spec spec #f)
        ,(if keys keys #f)
        ,(if mode mode #f)))))

;; (when-mode mode-name body ...)
;; Register BODY as an 'after-mode-change callback that only runs when the
;; buffer mode is MODE-NAME (a string or a symbol, compared with qe-mode).
;; The test is inside the callback on purpose: editor hooks are global, so
;; every buffer mode switch calls every callback.
(define-macro (when-mode mode-name . body)
  `(qe-add-hook 'after-mode-change
                (lambda ()
                  (let ((want (qe-core->string ,mode-name)))
                    (if (equal? (qe-mode) want)
                        (begin ,@body))))))

;;; ---------------------------------------------------------------------
;;; 3. Configuration DSL
;;;
;;; Thin, validating wrappers over the qe-* primitives: they turn symbols
;;; into the strings QEmacs expects and they never fail silently (qe-bind
;;; raises 'invalid-key / 'unknown-command / 'unknown-mode).
;;; ---------------------------------------------------------------------

;; (global-set-key "C-c b" 'insert-box-comment)
(define (global-set-key keys command)
  (qe-bind keys command))

;; (local-set-key "C-c b" 'my-command [mode])
;; Bind in the key table of MODE, default: the mode of the current buffer.
(define (local-set-key keys command . mode)
  (qe-bind keys command
           (if (null? mode) (qe-mode) (qe-core->string (car mode)))))

;; (get-var 'tab-width) -> integer, string or #f
(define (get-var name)
  (qe-get-var (qe-core->string name)))

;; (set-var! 'tab-width 4) -> #t, or #f for a read only / invalid variable
(define (set-var! name value)
  (qe-set-var (qe-core->string name) value))

;; (set-style! 'comment "color" "#336699")
(define (set-style! style property value)
  (qe-set-style (qe-core->string style)
                (qe-core->string property)
                (qe-core->string value)))

;; (define-color! 'my-green "#00ff00")
(define (define-color! name value)
  (qe-define-color (qe-core->string name) (qe-core->string value)))

;; (add-hook! 'before-save trim-blanks [append?])
;; APPEND? nil prepends (the qe-add-hook default), non-nil appends.
(define (add-hook! hook proc . append?)
  (apply qe-add-hook (cons hook (cons proc append?))))

;; (remove-hook! 'before-save trim-blanks) -> #t when it was registered
(define (remove-hook! hook proc)
  (qe-remove-hook hook proc))

;;; ---------------------------------------------------------------------
;;; 4. Short aliases
;;;
;;; Every alias is a plain definition of the C primitive, so signatures and
;;; error messages are exactly the documented qe-* ones.  None of these
;;; names exists in s7 11.9 or in R5RS, which is why the error prone ones
;;; (load, error, read, write, delete, list, car, cdr, append, ...) are
;;; deliberately not aliased.
;;; ---------------------------------------------------------------------

;; cursor, lines and characters
(define point qe-point)                     ; (point) -> offset
(define point-max qe-point-max)             ; (point-max) -> buffer size
(define goto-char qe-goto-char)             ; (goto-char pos) -> pos
(define mark qe-mark)                       ; (mark) -> offset
(define set-mark! qe-set-mark)              ; (set-mark! [pos]) -> pos
(define bol qe-bol)                         ; (bol [pos]) -> line start
(define eol qe-eol)                         ; (eol [pos]) -> line end
(define goto-line qe-goto-line)             ; (goto-line line [col])
(define line-number qe-line-number)         ; (line-number [pos])
(define column-number qe-column-number)     ; (column-number [pos])
(define char-after qe-char-after)           ; (char-after [pos]) -> #f at eof

;; text and search
(define buffer-string qe-buffer-string)     ; (buffer-string [start end])
(define insert qe-insert)                   ; (insert str ...)
(define delete-region qe-delete-region)     ; (delete-region start end)
(define replace-string qe-replace-string)   ; (replace-string from to [delimited])
(define search-forward qe-search-forward)   ; (search-forward str [bound no-move])
(define re-search-forward qe-re-search-forward) ; (re-search-forward pat [bound flags])

;; buffers
(define buffer-name qe-buffer-name)         ; (buffer-name) -> string
(define buffer-file-name qe-buffer-file-name)
(define buffer-modified? qe-buffer-modified?)
(define read-only? qe-read-only?)
(define buffer-list qe-buffer-list)         ; (buffer-list [include-system])
(define switch-buffer qe-switch-buffer)     ; (switch-buffer name) -> boolean
(define find-file qe-find-file)             ; (find-file path) -> boolean
(define save-buffer qe-save-buffer)         ; (save-buffer) -> byte count
(define write-file qe-write-file)           ; (write-file path) -> byte count

;; mode and UI
(define mode qe-mode)                       ; (mode) -> string
(define set-mode! qe-set-mode)              ; (set-mode! name) -> boolean
(define redraw qe-redraw)                   ; (redraw)
(define message qe-message)                 ; (message str) -> status line
