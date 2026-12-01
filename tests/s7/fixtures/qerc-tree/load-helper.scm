;; Plain Scheme configuration file, loaded through the s7 config loader with
;;   +load qerc-tree/load-helper.scm        (from the qe command line)
;;   M-x load-config-file                   (interactively)
;;   (qe-cmd "load-config-file" "...")      (from Scheme)
;; No qescript wrapper and no (s7-eval ...) bootstrap is involved: the "scm"
;; extension is registered by the s7 bridge, so qe evaluates the file in the
;; normal rootlet (restricted == 0).

(define load-helper-marker 7)
(qe-set-var "load-helper-seen" 11)
