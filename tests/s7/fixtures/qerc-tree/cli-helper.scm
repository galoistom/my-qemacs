;; Loaded with
;;   ./qe -nw -q --s7-load qerc-tree/cli-helper.scm <outfile> +load ...
;; by tests/s7/cases/11_native_config_qerc.qe (a nested qe run).
;;
;; --s7-load is the start up queue of the s7 bridge: it evaluates a plain
;; Scheme file while the command line is parsed, before the file arguments
;; are opened, so a configuration file can define procedures and variables
;; that the rest of the session uses.  Again: no qescript, no wrapper.

(define cli-load-marker 42)
(qe-set-var "cli-load-seen" 21)
