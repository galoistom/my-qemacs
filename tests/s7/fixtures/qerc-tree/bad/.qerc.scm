;; A .qerc.scm with a syntax error (unbalanced parenthesis): the whole file
;; is skipped, the error is reported in *errors* and the file that triggered
;; the loading is still opened by qe.
(qe-set-var "bad-qerc" 1)
(this form is never (closed
