/*
 * QEmacs s7 Scheme bridge - Scheme hooks and native .scm / .qerc.scm config
 * loaders (Wave 2 / Agent F)
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * This file owns two features:
 *
 *  1. The Scheme side of the core extension hooks (qe.h QEHookId):
 *
 *       (qe-add-hook 'before-save proc [append?]) -> #t
 *       (qe-remove-hook 'before-save proc)         -> #t / #f
 *       (qe-hooks ['before-save])                  -> list
 *
 *     'before-save, 'after-save, 'after-mode-change and 'after-load-file
 *     map to QE_HOOK_BEFORE_SAVE, QE_HOOK_AFTER_SAVE,
 *     QE_HOOK_AFTER_MODE_CHANGE and QE_HOOK_AFTER_LOAD_FILE.
 *
 *     Attachment to the C hook list is *lazy*: qe_add_hook() is only called
 *     the first time a Scheme callback is registered for an id, and
 *     qe_remove_hook() drops it again when the last callback of that id is
 *     removed.  An unused hook therefore costs a single NULL test in
 *     qe_run_hooks() and nothing else.
 *
 *     The C trampoline iterates over a *snapshot* of the registered
 *     procedures, calls each one through the Scheme level catch wrapper
 *     described below, reports the error and continues with the remaining
 *     callbacks: one broken callback can neither abort the others nor stop
 *     the editor from saving the user's buffer.  The window is revalidated
 *     with qe_check_window() after every callback.
 *
 *  2. The native Scheme config loaders, registered as the "scm" extension:
 *
 *       qe_register_config_loader(qs, "scm", s7_config_loader)
 *
 *     - unrestricted (restricted == 0): ~/.qe/init.scm, "+load foo.scm" and
 *       --s7-load.  The file is evaluated with qe_s7_load_file() in the
 *       normal rootlet, exactly like any other Scheme file.
 *
 *     - restricted (restricted == 1): ".qerc.scm" project files.  The file
 *       is evaluated in a cached s7_inlet environment that is seeded with a
 *       whitelist of pure Scheme basics plus the safe configuration
 *       primitives (qe-get-var, qe-set-var, qe-set-mode, qe-mode, qe-bind,
 *       qe-set-style, qe-define-color, qe-message, qe-add-hook) and with
 *       nothing else.
 *
 *     IMPORTANT: this restriction is *misuse prevention*, not an
 *     adversarial sandbox.  An s7 environment inherits the rootlet, so an
 *     inlet alone would still expose every global binding; the whitelist is
 *     therefore enforced by a static check of every datum read from the
 *     file (a symbol may only reference a whitelisted name, a binding
 *     introduced by the file itself, or a keyword literal).  That stops
 *     accidental damage from a typo or a copy/pasted snippet -- it does not
 *     stop a determined attacker, who could for example shadow a whitelisted
 *     name with a hostile binding.  Do not run .qerc.scm files from
 *     untrusted sources.
 *
 * Rationale for the catch wrapper: an error signalled while a callback runs
 * *inside* an ongoing s7 evaluation cannot be caught by a nested C level
 * s7_call_with_catch() -- error_nr() picks the topmost catcher on the s7 op
 * stack and restore_jump_info() re-throws past intermediate C frames.  Every
 * callback is therefore called as
 *
 *     (catch #t (lambda () (proc)) (lambda (type info)
 *                                    (list 'qe--error type info)))
 *
 * from a C thunk, so that a Scheme error becomes an ordinary s7 value and
 * this C frame regains control (see prim_protected_call() in qe_s7_prim.c
 * for the detailed analysis).
 *
 * Other rules inherited from Wave 1:
 *   - s7_format() returns a pointer into unprotected memory: messages are
 *     built in local char buffers with snprintf(), never handed back to s7;
 *   - s7_cadr()/s7_caddr() are avoided on possibly short argument lists;
 *   - optional arguments are located by walking the argument list.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qe_s7_internal.h"

/***************************************************************/
/* Small helpers                                               */

/* Optional argument IDX of ARGS, or NULL when it was not supplied (the
 * argument list is walked because s7_cadr() of a short list returns an
 * internal sentinel). */
static s7_pointer hooks_opt(s7_scheme *sc, s7_pointer args, int idx)
{
    s7_pointer p;
    int i;

    for (i = 0, p = args; i < idx && s7_is_pair(p); i++)
        p = s7_cdr(p);
    if (!s7_is_pair(p))
        return NULL;
    p = s7_car(p);
    if (p == s7_f(sc) || p == s7_undefined(sc))
        return NULL;
    return p;
}

/* GC safe list accumulation (the intermediate pairs are kept alive across
 * the s7_cons() allocations that can trigger a collection). */
typedef struct HooksList {
    s7_pointer head;
    s7_int loc;
} HooksList;

static void hooks_list_init(s7_scheme *sc, HooksList *hl)
{
    hl->head = s7_nil(sc);
    hl->loc = s7_gc_protect(sc, hl->head);
}

static void hooks_list_push(s7_scheme *sc, HooksList *hl, s7_pointer elem)
{
    hl->head = s7_cons(sc, elem, hl->head);
    if (hl->loc)
        s7_gc_protect_via_location(sc, hl->head, hl->loc);
}

static s7_pointer hooks_list_done(s7_scheme *sc, HooksList *hl)
{
    s7_pointer res = hl->head;

    if (hl->loc)
        s7_gc_unprotect_at(sc, hl->loc);
    hl->loc = 0;
    return res;
}

/***************************************************************/
/* Scheme level catch wrapper                                  */
/*
 * (lambda (proc)
 *    (catch #t (lambda () (proc))
 *               (lambda (type info) (list 'qe--error type info))))
 *
 * Created once by qe_s7_register_hook_primitives().  Both the hook
 * callbacks (zero argument thunks) and the .qerc.scm reader/evaluator
 * thunks are called through it.
 */
static s7_pointer hooks_catch_proc;
static s7_int hooks_catch_loc;
static s7_pointer hooks_error_sym;      /* the 'qe--error marker, interned */
static s7_int hooks_error_loc;
static int hooks_alive;                 /* cleared by qe_s7_hooks_shutdown() */

/* Render the error info of a (qe--error type info) result into BUF.  The
 * s7 string is only used for the duration of the snprintf() call, and the
 * list holding it is protected by the caller. */
static void hooks_error_text(s7_scheme *sc, s7_pointer res, char *buf,
                             size_t size)
{
    s7_pointer rest, info, str;
    size_t i;

    if (size == 0)
        return;
    buf[0] = '\0';
    rest = s7_cdr(res);
    if (!s7_is_pair(rest) || !s7_is_pair(s7_cdr(rest))) {
        snprintf(buf, size, "error in callback");
        return;
    }
    info = s7_car(s7_cdr(rest));
    str = s7_object_to_string(sc, info, false);
    snprintf(buf, size, "%s", s7_is_string(str) ? s7_string(str) : "error");
    /* keep the *errors* record on a single line */
    for (i = 0; buf[i] != '\0'; i++) {
        if (buf[i] == '\n' || buf[i] == '\r')
            buf[i] = ' ';
    }
}

/* Call PROC (a zero argument procedure) through the Scheme catch wrapper.
 * Returns 1 when PROC completed, 0 when it raised an error (already
 * reported) or when the evaluation was interrupted / too deeply nested. */
static int hooks_catch_call(EditState *s, s7_pointer proc,
                            const char *context, s7_pointer *valp)
{
    QES7State *st = qe_s7_state();
    s7_scheme *sc = st->sc;
    s7_pointer wrapper, args, res = s7_f(sc), err_sym;
    char msg[512];
    int ok;

    if (valp)
        *valp = s7_f(sc);
    if (!sc || !hooks_alive || !s7_is_procedure(proc))
        return 0;

    if (hooks_catch_loc <= 0 || hooks_error_loc <= 0) {
        /* registration did not complete: run the callback unprotected,
           qe_s7_call_proc() still catches C level errors */
        return qe_s7_call_proc(s, proc, s7_nil(sc), context, valp);
    }
    err_sym = s7_gc_protected_at(sc, hooks_error_loc);
    wrapper = s7_gc_protected_at(sc, hooks_catch_loc);
    if (!s7_is_procedure(wrapper)) {
        /* registration did not complete: run the callback unprotected,
           qe_s7_call_proc() still catches C level errors */
        return qe_s7_call_proc(s, proc, s7_nil(sc), context, valp);
    }
    args = s7_list(sc, 1, proc);        /* PROC is rooted by its owner */
    ok = qe_s7_call_proc(s, wrapper, args, context, &res);
    if (!ok)                            /* interrupted, depth exceeded or a C
                                           level error: already reported */
        return 0;
    if (s7_is_pair(res) && s7_car(res) == err_sym) {
        s7_int loc = s7_gc_protect(sc, res);

        hooks_error_text(sc, res, msg, sizeof(msg));
        s7_gc_unprotect_at(sc, loc);
        qe_s7_report_error(s,
                           s && s->b->filename[0] ? s->b->filename
                           : (s ? s->b->name : NULL),
                           0, context, msg, NULL);
        return 0;
    }
    if (valp)
        *valp = res;
    return 1;
}

/***************************************************************/
/* Hook registry                                               */

typedef struct QES7HookReg {
    s7_pointer proc;
    int64_t gc_id;
} QES7HookReg;

typedef struct QES7HookChain {
    QEHookId id;
    const char *name;           /* Scheme symbol, e.g. "before-save" */
    const char *context;        /* error record context */
    QES7HookReg *regs;
    int count, size;
    int attached;               /* qe_add_hook() already called */
} QES7HookChain;

static QES7HookChain hook_chains[QE_HOOK_NB] = {
    { QE_HOOK_BEFORE_SAVE, "before-save", "before-save-hook", NULL, 0, 0, 0 },
    { QE_HOOK_AFTER_SAVE, "after-save", "after-save-hook", NULL, 0, 0, 0 },
    { QE_HOOK_AFTER_MODE_CHANGE, "after-mode-change", "after-mode-change-hook",
      NULL, 0, 0, 0 },
    { QE_HOOK_AFTER_LOAD_FILE, "after-load-file", "after-load-file-hook",
      NULL, 0, 0, 0 },
};

static void hooks_trampoline(EditState *s, void *opaque);

static QES7HookChain *hooks_chain_from(s7_scheme *sc, s7_pointer arg,
                                       const char *caller)
{
    const char *name;
    int i;

    if (s7_is_symbol(arg)) {
        name = s7_symbol_name(arg);
    } else if (s7_is_string(arg)) {
        name = s7_string(arg);
    } else {
        qe_s7_raise(sc, "wrong-type-arg",
                    "%s: hook symbol expected ('before-save, 'after-save,"
                    " 'after-mode-change or 'after-load-file)", caller);
        return NULL;
    }
    for (i = 0; i < QE_HOOK_NB; i++) {
        if (strcmp(hook_chains[i].name, name) == 0)
            return &hook_chains[i];
    }
    qe_s7_raise(sc, "unknown-hook",
                "%s: unknown hook '%s' (expected before-save, after-save,"
                " after-mode-change or after-load-file)", caller, name);
    return NULL;
}

static int hooks_chain_find(QES7HookChain *ch, s7_pointer proc)
{
    int i;

    for (i = 0; i < ch->count; i++) {
        if (ch->regs[i].proc == proc)
            return i;
    }
    return -1;
}

/* Lazy attachment: only the first Scheme callback of an id installs the C
 * trampoline, and the last removal uninstalls it again. */
static int hooks_chain_attach(QEmacsState *qs, QES7HookChain *ch)
{
    if (ch->attached)
        return 0;
    if (!qs) {
        if (!(qs = qe_s7_state()->qs))
            return -1;
    }
    if (qe_add_hook(qs, ch->id, hooks_trampoline, (void *)(intptr_t)ch->id) < 0)
        return -1;
    ch->attached = 1;
    return 0;
}

static void hooks_chain_detach(QEmacsState *qs, QES7HookChain *ch)
{
    if (!ch->attached)
        return;
    if (qs)
        qe_remove_hook(qs, ch->id, hooks_trampoline, (void *)(intptr_t)ch->id);
    ch->attached = 0;
}

/* The C hook entry point.  Everything it needs is found through OPAQUE,
 * which carries the QEHookId (qe_add_hook() never coalesces two different
 * ids because the opaque pointers differ). */
static void hooks_trampoline(EditState *s, void *opaque)
{
    QEmacsState *qs = s ? s->qs : NULL;
    QES7HookChain *ch;
    QES7HookReg *snap;
    int id = (int)(intptr_t)opaque;
    int i, n;

    if (!qs || (unsigned)id >= (unsigned)QE_HOOK_NB)
        return;
    ch = &hook_chains[id];
    if (!hooks_alive || ch->count <= 0)
        return;

    /* iterate over a snapshot: a callback may add or remove callbacks (and
       may remove itself) while we run */
    n = ch->count;
    snap = qe_malloc_array(QES7HookReg, n);
    if (!snap)
        return;
    memcpy(snap, ch->regs, n * sizeof(*snap));

    for (i = 0; i < n; i++) {
        QES7State *st = qe_s7_state();
        s7_scheme *sc = st->sc;
        s7_pointer proc;

        if (!hooks_alive || !sc)
            break;
        /* the callback may have been removed (and its GC reference
           released) after the snapshot was taken */
        proc = qe_s7_gc_get(sc, snap[i].gc_id);
        if (!s7_is_procedure(proc))
            continue;
        /* a failing callback is reported and skipped: the remaining
           callbacks still run and the editor keeps saving the buffer */
        hooks_catch_call(s, proc, ch->context, NULL);
        /* the callback may have killed the window: stop the chain */
        if (!qe_check_window(qs, &s))
            break;
    }
    qe_free(&snap);
}

/***************************************************************/
/* Hook primitives                                             */

static s7_pointer g_qe_add_hook(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;
    QES7HookChain *ch;
    s7_pointer proc, append;
    int i;

    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-add-hook: interrupted");
    ch = hooks_chain_from(sc, s7_car(args), "qe-add-hook");
    if (!ch)
        return s7_f(sc);
    proc = s7_is_pair(s7_cdr(args)) ? s7_car(s7_cdr(args)) : NULL;
    if (!proc || !s7_is_procedure(proc))
        qe_s7_raise(sc, "wrong-type-arg",
                    "qe-add-hook: a procedure is expected as second argument"
                    " for hook '%s'", ch->name);
    append = hooks_opt(sc, args, 2);

    if (!hooks_alive)
        qe_s7_raise(sc, "not-initialized",
                    "qe-add-hook: the s7 bridge is not initialized");
    if (hooks_chain_find(ch, proc) >= 0)
        return s7_t(sc);        /* already registered: no duplicate */

    if (ch->count >= ch->size) {
        int n = ch->size ? ch->size * 2 : 4;

        if (!qe_realloc_array(&ch->regs, n))
            qe_s7_raise(sc, "out-of-memory", "qe-add-hook: out of memory");
        ch->size = n;
    }
    if (append && s7_boolean(sc, append)) {
        i = ch->count;          /* append: run after the existing ones */
    } else {
        i = 0;                  /* default is Emacs' add-hook: prepend */
        memmove(ch->regs + 1, ch->regs, ch->count * sizeof(*ch->regs));
    }
    ch->regs[i].proc = proc;
    ch->regs[i].gc_id = qe_s7_gc_hold(sc, proc);
    ch->count++;
    hooks_chain_attach(qs, ch);
    return s7_t(sc);
}

static s7_pointer g_qe_remove_hook(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QES7HookChain *ch;
    s7_pointer proc;
    int i;

    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-remove-hook: interrupted");
    ch = hooks_chain_from(sc, s7_car(args), "qe-remove-hook");
    if (!ch)
        return s7_f(sc);
    proc = s7_is_pair(s7_cdr(args)) ? s7_car(s7_cdr(args)) : NULL;
    if (!proc || !s7_is_procedure(proc))
        qe_s7_raise(sc, "wrong-type-arg",
                    "qe-remove-hook: a procedure is expected as second"
                    " argument for hook '%s'", ch->name);

    i = hooks_chain_find(ch, proc);
    if (i < 0)
        return s7_f(sc);
    if (ch->regs[i].gc_id)
        qe_s7_gc_release(sc, ch->regs[i].gc_id);
    memmove(ch->regs + i, ch->regs + i + 1,
            (ch->count - i - 1) * sizeof(*ch->regs));
    ch->count--;
    if (ch->count == 0) {
        /* back to zero overhead when nothing is registered */
        hooks_chain_detach(st->qs, ch);
        qe_free(&ch->regs);
        ch->size = 0;
    }
    return s7_t(sc);
}

/* Build the list of procedures of CH, in registration order. */
static s7_pointer hooks_chain_list(s7_scheme *sc, QES7HookChain *ch)
{
    HooksList hl;
    int i;

    hooks_list_init(sc, &hl);
    for (i = ch->count - 1; i >= 0; i--)
        hooks_list_push(sc, &hl, ch->regs[i].proc);
    return hooks_list_done(sc, &hl);
}

static s7_pointer g_qe_hooks(s7_scheme *sc, s7_pointer args)
{
    s7_pointer arg = hooks_opt(sc, args, 0);

    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-hooks: interrupted");
    if (arg) {
        QES7HookChain *ch = hooks_chain_from(sc, arg, "qe-hooks");

        if (!ch)
            return s7_f(sc);
        return hooks_chain_list(sc, ch);
    }
    /* no argument: ((before-save proc ...) (after-save ...) ...) */
    {
        HooksList hl;
        int i;

        hooks_list_init(sc, &hl);
        for (i = QE_HOOK_NB - 1; i >= 0; i--) {
            QES7HookChain *ch = &hook_chains[i];
            s7_pointer sub = hooks_chain_list(sc, ch);
            s7_int loc = s7_gc_protect(sc, sub);
            s7_pointer item;

            item = s7_cons(sc, s7_make_symbol(sc, ch->name), sub);
            s7_gc_unprotect_at(sc, loc);
            loc = s7_gc_protect(sc, item);
            hooks_list_push(sc, &hl, item);
            s7_gc_unprotect_at(sc, loc);
        }
        return hooks_list_done(sc, &hl);
    }
}

/***************************************************************/
/* Restricted .qerc.scm environment                            */
/*
 * The whitelist below is what a .qerc.scm file may reference.  It is a
 * misuse-prevention list, not a security boundary (see the file header).
 *
 * Keep this table in sync with the "restricted .qerc.scm" section of
 * S7_SCHEME.md: every name here is documented there, and nothing else is
 * available to a project configuration file.
 */
static const char *const qerc_whitelist[] = {
    /* pure Scheme syntax */
    "define", "if", "cond", "let", "let*", "begin", "lambda", "quote",
    "and", "or", "set!", "else", "when", "unless",
    /* pure Scheme procedures */
    "+", "-", "*", "/", "<", "<=", ">", ">=", "=",
    "eq?", "equal?", "not", "list", "car", "cdr", "cons", "map", "filter",
    "for-each", "string-append", "string->number", "number->string",
    "length", "null?", "pair?", "list?", "append", "reverse",
    "number?", "string?", "symbol?", "list-ref", "list-tail", "assoc",
    "member", "memv", "string-length", "substring", "string=?",
    "string->list", "list->string", "char=?",
    /* safe configuration primitives: they only customise the editor */
    "qe-get-var", "qe-set-var", "qe-set-mode", "qe-mode", "qe-bind",
    "qe-set-style", "qe-define-color", "qe-message", "qe-add-hook",
};

/* Names explicitly *not* available, only used to improve the error
 * message (they are rejected anyway because they are not whitelisted). */
static const char *const qerc_denied[] = {
    "open-output-file", "open-input-file", "system", "delete-file",
    "load", "eval", "eval-string", "call-with-output-file",
    "with-output-to-file", "qe-shell-command", "qe-delete-region",
    "qe-insert", "qe-kill-buffer", "qe-cmd", "qe-write-file",
    "qe-save-buffer", "qe-with-buffer", "qe-find-file", "qe-define-command",
};

/* Growable set of symbol names introduced by the file itself (define,
 * lambda, let, ...).  These are allowed in addition to the whitelist. */
typedef struct QercNames {
    char **names;
    int count, size;
} QercNames;

static int qerc_names_has(const QercNames *set, const char *name)
{
    int i;

    for (i = 0; i < set->count; i++) {
        if (strcmp(set->names[i], name) == 0)
            return 1;
    }
    return 0;
}

static void qerc_names_add(QercNames *set, const char *name)
{
    char *copy;

    if (!name || !*name || qerc_names_has(set, name))
        return;
    if (set->count >= set->size) {
        int n = set->size ? set->size * 2 : 16;

        if (!qe_realloc_array(&set->names, n))
            return;
        set->size = n;
    }
    copy = qe_strdup(name);
    if (copy)
        set->names[set->count++] = copy;
}

static void qerc_names_free(QercNames *set)
{
    int i;

    for (i = 0; i < set->count; i++)
        qe_free(&set->names[i]);
    qe_free(&set->names);
    set->count = set->size = 0;
}

static const char *qerc_denied_name(const char *name)
{
    int i;

    for (i = 0; i < countof(qerc_denied); i++) {
        if (strcmp(qerc_denied[i], name) == 0)
            return qerc_denied[i];
    }
    return NULL;
}

static int qerc_whitelisted(const char *name)
{
    int i;

    for (i = 0; i < countof(qerc_whitelist); i++) {
        if (strcmp(qerc_whitelist[i], name) == 0)
            return 1;
    }
    return 0;
}

/* Record every symbol the form binds, anywhere in the form tree: parameters
 * and names introduced by define, lambda, let, let* and letrec.  This is a
 * deliberately simple whole-file pre-pass (a name bound in one place is
 * accepted everywhere in the file), which keeps small config files readable
 * without implementing a full scope analyser. */
static void qerc_collect_params(s7_pointer params, QercNames *set)
{
    s7_pointer p;

    if (s7_is_symbol(params)) {
        qerc_names_add(set, s7_symbol_name(params));
        return;
    }
    for (p = params; s7_is_pair(p); p = s7_cdr(p)) {
        s7_pointer item = s7_car(p);

        if (s7_is_symbol(item))
            qerc_names_add(set, s7_symbol_name(item));
        else if (s7_is_pair(item))
            qerc_collect_params(item, set);
    }
    if (s7_is_symbol(p))            /* (lambda (a . rest) ...) */
        qerc_names_add(set, s7_symbol_name(p));
}

static void qerc_collect_binders(s7_pointer form, QercNames *set)
{
    s7_pointer p;

    if (!s7_is_pair(form))
        return;
    if (s7_is_symbol(s7_car(form))) {
        const char *name = s7_symbol_name(s7_car(form));
        s7_pointer rest = s7_cdr(form);

        if (strcmp(name, "define") == 0 && s7_is_pair(rest)) {
            s7_pointer sig = s7_car(rest);

            if (s7_is_symbol(sig)) {
                qerc_names_add(set, s7_symbol_name(sig));
            } else if (s7_is_pair(sig)) {
                if (s7_is_symbol(s7_car(sig)))
                    qerc_names_add(set, s7_symbol_name(s7_car(sig)));
                qerc_collect_params(s7_cdr(sig), set);
            }
        } else if (strcmp(name, "lambda") == 0 && s7_is_pair(rest)) {
            qerc_collect_params(s7_car(rest), set);
        } else if ((strcmp(name, "let") == 0 || strcmp(name, "let*") == 0 ||
                    strcmp(name, "letrec") == 0) && s7_is_pair(rest)) {
            s7_pointer binds = s7_car(rest);

            if (s7_is_symbol(binds)) {  /* named let */
                qerc_names_add(set, s7_symbol_name(binds));
                if (s7_is_pair(s7_cdr(rest)))
                    binds = s7_car(s7_cdr(rest));
            }
            for (p = binds; s7_is_pair(p); p = s7_cdr(p)) {
                s7_pointer b = s7_car(p);

                if (s7_is_symbol(b))
                    qerc_names_add(set, s7_symbol_name(b));
                else if (s7_is_pair(b) && s7_is_symbol(s7_car(b)))
                    qerc_names_add(set, s7_symbol_name(s7_car(b)));
            }
        }
    }
    for (p = form; s7_is_pair(p); p = s7_cdr(p)) {
        s7_pointer item = s7_car(p);

        if (s7_is_pair(item))
            qerc_collect_binders(item, set);
    }
}

/* Verify that FORM only references whitelisted names, names bound by the
 * file or keyword literals.  Sets *BADP to the first offending symbol name
 * and returns 0. */
static int qerc_check_form(s7_scheme *sc, s7_pointer form,
                           const QercNames *set, const char **badp)
{
    s7_pointer p;

    if (s7_is_symbol(form)) {
        const char *name = s7_symbol_name(form);

        if (name[0] == ':')         /* keyword literal, self evaluating */
            return 1;
        if (qerc_whitelisted(name) || qerc_names_has(set, name))
            return 1;
        *badp = name;
        return 0;
    }
    if (s7_is_pair(form)) {
        s7_pointer head = s7_car(form);

        /* quoted data is never evaluated: do not interpret its symbols */
        if (s7_is_symbol(head) && strcmp(s7_symbol_name(head), "quote") == 0)
            return 1;
        if (!qerc_check_form(sc, head, set, badp))
            return 0;
        for (p = s7_cdr(form); s7_is_pair(p); p = s7_cdr(p)) {
            if (!qerc_check_form(sc, s7_car(p), set, badp))
                return 0;
        }
        if (!s7_is_null(sc, p))
            return qerc_check_form(sc, p, set, badp);
        return 1;
    }
    if (s7_is_vector(form)) {
        s7_int i, n = s7_vector_length(form);

        for (i = 0; i < n; i++) {
            if (!qerc_check_form(sc, s7_vector_ref(sc, form, i), set, badp))
                return 0;
        }
    }
    return 1;                       /* numbers, strings, chars, booleans... */
}

/***************************************************************/
/* .qerc.scm reader and evaluator thunks                       */
/*
 * Both run inside the Scheme catch wrapper, so a read error (unbalanced
 * parenthesis) or an error raised by a form becomes a value instead of
 * unwinding into the editor.  All operands travel through the GC registry:
 * s7 cannot see C globals.
 */
static const char *qerc_src_file;       /* set while reading one file */
static int64_t qerc_src_port_id;
static int qerc_src_line;

static int64_t qerc_form_id;            /* operands of the eval thunk */
static int64_t qerc_env_id;

/* thunk: read the next datum of the config file */
static s7_pointer g_qerc_read(s7_scheme *sc, s7_pointer args)
{
    s7_pointer port, form;

    (void)args;
    if (qe_s7_check_interrupt(sc))      /* C-g during a long file */
        return s7_eof_object(sc);
    port = qe_s7_gc_get(sc, qerc_src_port_id);
    if (!s7_is_input_port(sc, port)) {
        s7_int loc;

        if (!qerc_src_file)
            return s7_eof_object(sc);
        /* open-input-file raises when the file cannot be opened; the raise
           is turned into a reported error by the catch wrapper */
        port = s7_open_input_file(sc, qerc_src_file, "r");
        if (!port)
            return s7_eof_object(sc);
        /* root the fresh port before qe_s7_gc_hold() allocates */
        loc = s7_gc_protect(sc, port);
        qerc_src_port_id = qe_s7_gc_hold(sc, port);
        s7_gc_unprotect_at(sc, loc);
    }
    qerc_src_line = (int)s7_port_line_number(sc, port);
    form = s7_read(sc, port);
    return form ? form : s7_eof_object(sc);
}

/* thunk: evaluate the pending form in the restricted environment */
static s7_pointer g_qerc_eval(s7_scheme *sc, s7_pointer args)
{
    s7_pointer form = qe_s7_gc_get(sc, qerc_form_id);
    s7_pointer env = qe_s7_gc_get(sc, qerc_env_id);

    (void)args;
    if (qe_s7_check_interrupt(sc))
        return s7_f(sc);
    if (!form || form == s7_undefined(sc))
        return s7_f(sc);
    if (!s7_is_let(env))
        env = s7_rootlet(sc);
    return s7_eval(sc, form, env);
}

/* Cached whitelist template environment; a fresh sublet is made from it for
 * every file so that definitions do not leak between .qerc.scm files. */
static s7_pointer qerc_env_template;
static s7_int qerc_env_template_loc;

static s7_pointer qerc_build_template(s7_scheme *sc)
{
    s7_pointer head, env;
    s7_int head_loc, env_loc;
    int i;

    if (qerc_env_template_loc) {
        s7_pointer cached = s7_gc_protected_at(sc, qerc_env_template_loc);

        if (s7_is_let(cached))
            return cached;
        qerc_env_template_loc = 0;      /* stale (should not happen) */
    }

    head = s7_nil(sc);
    head_loc = s7_gc_protect(sc, head);
    for (i = 0; i < countof(qerc_whitelist); i++) {
        s7_pointer val = s7_name_to_value(sc, qerc_whitelist[i]);
        s7_pointer sym, entry;
        s7_int entry_loc;

        if (!val || val == s7_undefined(sc))
            continue;       /* e.g. 'filter' is not bound in s7 11.9 */
        sym = s7_make_symbol(sc, qerc_whitelist[i]);
        entry = s7_cons(sc, sym, val);
        entry_loc = s7_gc_protect(sc, entry);
        head = s7_cons(sc, entry, head);
        s7_gc_unprotect_at(sc, entry_loc);
        s7_gc_protect_via_location(sc, head, head_loc);
    }
    env = s7_inlet(sc, head);
    s7_gc_unprotect_at(sc, head_loc);
    env_loc = s7_gc_protect(sc, env);
    qerc_env_template_loc = env_loc;
    qerc_env_template = env;
    return env;
}

/***************************************************************/
/* Config loader entry point                                   */
/*
 * qe_register_config_loader(qs, "scm", s7_config_loader) is installed by
 * qe_s7_hooks_init() so that:
 *
 *   ~/.qe/init.scm, "+load foo.scm"        -> restricted == 0, rootlet
 *   "<dir>/.qerc.scm" (project config)     -> restricted == 1, whitelist
 *
 * The restricted path never prevents the file that triggered the .qerc
 * loading from being opened: a failing form is reported through
 * qe_s7_report_error() (i.e. into *errors*, never the tty) and the loader
 * moves on to the next form.
 */

typedef struct QercForm {
    s7_pointer form;
    int line;
} QercForm;

static int qerc_loading;        /* recursion guard */

static int qerc_load_restricted(EditState *s, const char *filename)
{
    QES7State *st = qe_s7_state();
    s7_scheme *sc = st->sc;
    s7_pointer reader, head, p, env, saved_curlet, res;
    s7_int head_loc, env_loc;
    QercForm *entries;
    int *lines;
    QercNames binders;
    int count = 0, cap = 0, i, ok = 1, read_failed = 0;
    char msg[512];

    entries = NULL;
    lines = NULL;
    binders.names = NULL;
    binders.count = binders.size = 0;
    head = s7_nil(sc);
    head_loc = s7_gc_protect(sc, head);

    /* ---- pass 0: read every top level datum ---- */
    qerc_src_file = filename;
    qerc_src_port_id = 0;
    qerc_src_line = 1;
    reader = s7_make_function(sc, "qe--qerc-reader", g_qerc_read, 0, 0, false,
                              NULL);
    {
        s7_int reader_loc = s7_gc_protect(sc, reader);

        for (;;) {
            int *tmp;

            if (!hooks_catch_call(s, reader, "qerc-scm", &res)) {
                read_failed = 1;
                break;
            }
            if (res == s7_eof_object(sc))
                break;
            if (count >= cap) {
                cap = cap ? cap * 2 : 16;
                tmp = qe_realloc_array(&lines, cap);
                if (!tmp) {
                    read_failed = 1;
                    break;
                }
                if (!qe_realloc_array(&entries, cap)) {
                    read_failed = 1;
                    break;
                }
            }
            lines[count] = qerc_src_line;
            count++;
            /* protect the fresh datum, then link it: s7_cons allocates */
            {
                s7_int loc = s7_gc_protect(sc, res);

                head = s7_cons(sc, res, head);
                s7_gc_unprotect_at(sc, loc);
                s7_gc_protect_via_location(sc, head, head_loc);
            }
        }
        s7_gc_unprotect_at(sc, reader_loc);
    }
    /* close the port: the reader owns it through the GC registry */
    {
        s7_pointer port = qe_s7_gc_get(sc, qerc_src_port_id);

        if (s7_is_input_port(sc, port))
            s7_close_input_port(sc, port);
        if (qerc_src_port_id)
            qe_s7_gc_release(sc, qerc_src_port_id);
        qerc_src_port_id = 0;
    }
    qerc_src_file = NULL;
    if (read_failed) {
        ok = 0;
        goto done;
    }

    /* the list is in reverse order: restore file order */
    for (i = 0, p = head; s7_is_pair(p) && i < count; p = s7_cdr(p), i++) {
        int j = count - 1 - i;

        entries[j].form = s7_car(p);
        entries[j].line = lines[j];
    }

    /* ---- pass 1: collect the names the file itself binds ---- */
    for (i = 0; i < count; i++)
        qerc_collect_binders(entries[i].form, &binders);

    /* ---- pass 2: verify and evaluate, one datum at a time ---- */
    env = qerc_build_template(sc);
    env = s7_sublet(sc, env, s7_nil(sc));
    env_loc = s7_gc_protect(sc, env);
    qerc_env_id = qe_s7_gc_hold(sc, env);
    {
        s7_int eval_loc;

        /* the thunk reads its operands from the GC registry */
        reader = s7_make_function(sc, "qe--qerc-eval", g_qerc_eval, 0, 0,
                                  false, NULL);
        eval_loc = s7_gc_protect(sc, reader);
        for (i = 0; i < count; i++) {
            const char *bad = NULL;

            if (!qerc_check_form(sc, entries[i].form, &binders, &bad)) {
                const char *denied = qerc_denied_name(bad);

                snprintf(msg, sizeof(msg),
                         "'%s' is %s in a restricted .qerc.scm (only pure Scheme"
                         " and the qe-* configuration primitives are"
                         " allowed)",
                         bad, denied ? "blocked" : "not available");
                qe_s7_report_error(s, filename, entries[i].line, "qerc-scm",
                                   msg, NULL);
                ok = 0;
                continue;       /* skip the form, keep the rest of the file */
            }
            qerc_form_id = qe_s7_gc_hold(sc, entries[i].form);
            saved_curlet = s7_curlet(sc);
            if (!hooks_catch_call(s, reader, "qerc-scm", NULL))
                ok = 0;         /* reported by hooks_catch_call */
            s7_set_curlet(sc, saved_curlet);
            if (qerc_form_id)
                qe_s7_gc_release(sc, qerc_form_id);
            qerc_form_id = 0;
        }
        s7_gc_unprotect_at(sc, eval_loc);
    }
    if (qerc_env_id)
        qe_s7_gc_release(sc, qerc_env_id);
    qerc_env_id = 0;
    s7_gc_unprotect_at(sc, env_loc);

done:
    s7_gc_unprotect_at(sc, head_loc);
    qerc_names_free(&binders);
    qe_free(&entries);
    qe_free(&lines);
    return ok ? 0 : -1;
}

static int s7_config_loader(EditState *s, const char *filename, int restricted)
{
    QES7State *st = qe_s7_state();

    if (!filename)
        return -1;
    if (!qe_s7_ensure_init(s ? s->qs : st->qs))
        return -1;
    if (!restricted) {
        /* ~/.qe/init.scm, "+load foo.scm", --s7-load: ordinary Scheme file
           evaluated in the normal rootlet */
        return qe_s7_load_file(s, filename, NULL) ? 0 : -1;
    }
    if (qerc_loading) {
        qe_s7_report_error(s, filename, 1, "qerc-scm",
                           "recursive .qerc.scm load refused", NULL);
        return -1;
    }
    qerc_loading = 1;
    {
        int res = qerc_load_restricted(s, filename);

        qerc_loading = 0;
        return res;
    }
}

/***************************************************************/
/* Registration & lifecycle                                    */

void qe_s7_hooks_init(QEmacsState *qs)
{
    if (!qs)
        return;
    /* "scm" is the extension of both init.scm and .qerc.scm; qe.c
       dispatches on the extension and passes restricted == 1 for the
       project .qerc.<ext> files only */
    qe_register_config_loader(qs, "scm", s7_config_loader);
}

void qe_s7_register_hook_primitives(QES7State *st)
{
    s7_scheme *sc = st->sc;

    if (!sc)
        return;
    hooks_catch_proc = s7_eval_c_string(sc,
        "(lambda (proc)"
        "  (catch #t (lambda () (proc))"
        "    (lambda (type info) (list 'qe--error type info))))");
    hooks_catch_loc = s7_gc_protect(sc, hooks_catch_proc);
    hooks_error_sym = s7_make_symbol(sc, "qe--error");
    hooks_error_loc = s7_gc_protect(sc, hooks_error_sym);
    hooks_alive = 1;

    s7_define_function(sc, "qe-add-hook", g_qe_add_hook, 2, 1, false,
        "(qe-add-hook hook proc [append?]) -> #t\n\n"
        "Register PROC as a callback of the editor HOOK: 'before-save,\n"
        "'after-save, 'after-mode-change or 'after-load-file.  PROC is called\n"
        "with no argument while the hook fires; the current buffer is the one\n"
        "the event belongs to.  By default PROC runs before the callbacks\n"
        "already registered (like Emacs' add-hook); APPEND non-#f puts it\n"
        "after them.  Registering the same PROC twice is a no-op.  A callback\n"
        "that raises an error is reported in *errors* and the remaining\n"
        "callbacks still run, so a broken hook never stops a save.");

    s7_define_function(sc, "qe-remove-hook", g_qe_remove_hook, 2, 0, false,
        "(qe-remove-hook hook proc) -> boolean\n\n"
        "Remove PROC from the editor HOOK.  Returns #t when it was\n"
        "registered, #f otherwise.  Removing the last callback of a hook\n"
        "detaches the C trampoline, so an unused hook costs nothing.");

    s7_define_function(sc, "qe-hooks", g_qe_hooks, 0, 1, false,
        "(qe-hooks [hook]) -> list\n\n"
        "Without argument return ((before-save proc ...) (after-save ...)\n"
        "(after-mode-change ...) (after-load-file ...)) for all four hooks.\n"
        "With a HOOK symbol (a string naming the hook is accepted too) return\n"
        "the list of its callbacks, in execution order.");
}

void qe_s7_hooks_shutdown(QES7State *st)
{
    s7_scheme *sc = st ? st->sc : NULL;
    QEmacsState *qs = st ? st->qs : NULL;
    int i;

    hooks_alive = 0;
    for (i = 0; i < QE_HOOK_NB; i++) {
        QES7HookChain *ch = &hook_chains[i];
        int j;

        hooks_chain_detach(qs, ch);
        for (j = 0; j < ch->count; j++) {
            if (sc && ch->regs[j].gc_id)
                qe_s7_gc_release(sc, ch->regs[j].gc_id);
            ch->regs[j].gc_id = 0;
            ch->regs[j].proc = NULL;
        }
        ch->count = 0;
        qe_free(&ch->regs);
        ch->size = 0;
    }
    if (sc) {
        if (hooks_catch_loc)
            s7_gc_unprotect_at(sc, hooks_catch_loc);
        if (hooks_error_loc)
            s7_gc_unprotect_at(sc, hooks_error_loc);
        if (qerc_env_template_loc)
            s7_gc_unprotect_at(sc, qerc_env_template_loc);
    }
    hooks_catch_loc = hooks_error_loc = 0;
    qerc_env_template_loc = 0;
    hooks_catch_proc = hooks_error_sym = NULL;
    qerc_env_template = NULL;
    qerc_src_port_id = qerc_form_id = qerc_env_id = 0;
    qerc_src_file = NULL;
    qerc_loading = 0;
}
