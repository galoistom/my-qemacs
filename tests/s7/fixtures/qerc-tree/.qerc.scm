;; Restricted project configuration for tests/s7/fixtures/qerc-tree.
;;
;; qe evaluates this file (do_load_qerc) whenever a file below this
;; directory is opened: ".qerc.scm" is dispatched to the s7 bridge with
;; restricted == 1, so only the whitelist of pure Scheme basics and of the
;; safe qe-* configuration primitives is available.  This is misuse
;; prevention, not an adversarial sandbox: do not trust .qerc.scm files
;; from untrusted sources.

;; --- whitelisted configuration: this is what a project file is for -------
(qe-set-var "default-tab-width" 3)
(qe-set-var "qerc-marker" 42)
(qe-set-style "comment" "color" "#336699")
(qe-message "qerc applied")

;; a small helper defined by the file itself is allowed as well
(define (bump value)
  (+ value 1))

(qe-set-var "qerc-bumped" (bump 4))

;; --- the forms below must all be rejected by the whitelist checker ------
;; They are kept at the end of the file so that the safe settings above are
;; still applied; qe must open the file that triggered this .qerc anyway.
(qe-delete-region 0 1)
(open-output-file "/tmp/qe-s7-qerc-must-not-exist.txt")
(qe-insert "damage")

;; the restriction is a whitelist, not a list of dangerous names: even a
;; harmless s7 builtin that is not on the whitelist is refused
(display "qerc says hi")
