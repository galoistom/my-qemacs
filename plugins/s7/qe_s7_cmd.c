/*
 * QEmacs s7 Scheme bridge - L1 command bridge
 *
 * Copyright (c) 2026 QEmacs contributors.
 *
 * This file owns the bidirectional command channel:
 *
 *   (qe-cmd name . args)                                Scheme -> QEmacs
 *   (qe-define-command name proc [doc] [spec] [keys] [mode])
 *                                                       Scheme -> native CmdDef
 *   (qe-bind keys command [mode])
 *   (qe-unbind keys [mode])
 *   (qe-key-binding keys [mode])
 *
 * qe-cmd mirrors the qescript argument engine (qescript.c:1100-1260) and
 * exec_command()'s spec prefix guards (qe.c:5990-6011): the same default
 * value table, the same 'q' negation and the same '*'-'#' prefixes.  The
 * only difference is that every failure is a catchable Scheme error instead
 * of a silently ignored status line message.
 *
 * qe-define-command turns a Scheme procedure into a real CmdDef so that it
 * shows up in M-x completion, can be bound to keys and takes part in the
 * interactive argument machinery.  Only six C trampolines are needed: the
 * pseudo argument 'v' is appended to the argument spec so that CmdDef.val
 * (24 bits) carries the GC registry id of the Scheme procedure.
 */

#include <string.h>

#include "qe_s7_internal.h"

/***************************************************************/
/* Helpers                                                     */

/* Accept a Scheme string or symbol and return its C string.
   The pointer stays valid while the argument is reachable. */
static const char *s7_get_name(s7_scheme *sc, s7_pointer arg,
                               const char *caller)
{
    if (s7_is_string(arg))
        return s7_string(arg);
    if (s7_is_symbol(arg))
        return s7_symbol_name(arg);
    qe_s7_raise(sc, "wrong-type-arg", "%s: string or symbol expected, got %s",
                caller, s7_object_to_c_string(sc, arg));
    return NULL;
}

/* Same, but #f / #<undefined> means "argument was not supplied". */
static const char *s7_opt_name(s7_scheme *sc, s7_pointer arg,
                               const char *caller)
{
    if (!arg || arg == s7_f(sc) || arg == s7_undefined(sc))
        return NULL;
    return s7_get_name(sc, arg, caller);
}

static ModeDef *cmd_find_mode(s7_scheme *sc, const char *name,
                              const char *caller)
{
    QES7State *st = qe_s7_state();
    ModeDef *m;

    if (!name)
        return NULL;
    m = qe_find_mode(st->qs, name, 0);
    if (!m)
        qe_s7_raise(sc, "unknown-mode", "%s: unknown mode '%s'", caller, name);
    return m;
}

/* Parse and validate a key sequence string.  Returns the number of keys
   when the whole string is a valid key sequence, 0 otherwise.  This is
   needed because strtokeys() silently maps unknown key names to
   KEY_UNKNOWN instead of reporting an error. */
static int keys_validate(const char *keystr)
{
    unsigned int keys[MAX_KEYS];
    const char *p = keystr;
    int i, n, total = 0;

    while (p && *p) {
        n = strtokeys(p, keys, MAX_KEYS, &p);
        if (n <= 0)
            return 0;
        for (i = 0; i < n; i++) {
            if (keys[i] == KEY_UNKNOWN || keys[i] == KEY_NONE)
                return 0;
        }
        total += n;
    }
    return total;
}

/***************************************************************/
/* qe-cmd                                                      */

/* Free the argument strings duplicated for a single command call. */
static void cmd_free_strings(char **owned, int nb_args)
{
    int i;

    for (i = 0; i < nb_args; i++) {
        if (owned[i])
            qe_free(&owned[i]);
    }
}

static s7_pointer g_qe_cmd(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;
    QErrorContext ec;
    EditState *s;
    const CmdDef *d;
    const char *name, *r;
    CmdArgSpec cas;
    CmdArg cargs[MAX_CMD_ARGS];
    unsigned char ctypes[MAX_CMD_ARGS];
    char *owned[MAX_CMD_ARGS];
    s7_pointer rest, arg;
    int nb_args, nowned, ret, type;

    if (!qs)
        qe_s7_raise(sc, "no-window", "qe-cmd: s7 bridge is not initialized");
    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-cmd: interrupted");

    s = qe_s7_require_window(sc, "qe-cmd");
    if (!s)     /* not reached: qe_s7_require_window raises */
        return s7_f(sc);

    name = s7_get_name(sc, s7_car(args), "qe-cmd");
    d = qe_find_cmd(qs, name);
    if (!d)
        qe_s7_raise(sc, "unknown-command", "qe-cmd: unknown command '%s'",
                    name);

    /* strip the leading '*' and '#' spec prefixes, exactly like
       exec_command() does (qe.c:5990-6011) */
    r = d->spec;
    for (;;) {
        if (*r == '*') {
            r++;
            /* check_read_only() would also emit a status message; a raised
               error already tells the whole story, so test the flag here.
               The CBF_PROMPT modal dialog of exec_command() is deliberately
               not reproduced: it requires user interaction. */
            if (s->b->flags & BF_READONLY)
                qe_s7_raise(sc, "read-only-buffer",
                            "qe-cmd: %s: buffer is read only", d->name);
        } else
        if (*r == '#') {
            r++;
            if (s->flags & (WF_POPUP | WF_MINIBUF))
                qe_s7_raise(sc, "invalid-window",
                            "qe-cmd: %s requires a regular window", d->name);
        } else {
            break;
        }
    }

    /* build the C argument list: the window always comes first */
    memset(owned, 0, sizeof(owned));
    memset(cargs, 0, sizeof(cargs));
    nowned = 0;
    nb_args = 0;
    cargs[nb_args].s = s;
    ctypes[nb_args++] = CMD_ARG_WINDOW;

    rest = s7_cdr(args);

    while ((ret = parse_arg(&r, &cas)) != 0) {
        type = cas.arg_type;
        if (ret < 0 || nb_args >= MAX_CMD_ARGS) {
            cmd_free_strings(owned, nowned);
            qe_s7_raise(sc, "invalid-command",
                        "qe-cmd: invalid definition for command '%s'",
                        d->name);
        }
        cargs[nb_args].p = NULL;

        /* pseudo arguments take their value from the CmdDef itself and do
           not consume any Scheme argument */
        switch (type) {
        case CMD_ARG_WINDOW:
            cargs[nb_args].s = s;
            nb_args++;
            continue;
        case CMD_ARG_INTVAL:
            cargs[nb_args].n = d->val;
            nb_args++;
            continue;
        case CMD_ARG_STRINGVAL:
            /* kludge used by xxx-mode commands, must be the last argument */
            cargs[nb_args].p = cas.prompt;
            nb_args++;
            continue;
        default:
            break;
        }

        if (s7_is_null(sc, rest)) {
            /* no more arguments: mirror the default value table of
               qescript.c:1179-1201 (constraint 5.2 of the plan) */
            switch (type) {
            case CMD_ARG_INT | CMD_ARG_RAW_ARGVAL:
                cargs[nb_args].n = NO_ARG;
                break;
            case CMD_ARG_INT | CMD_ARG_NUM_ARGVAL:
                cargs[nb_args].n = 1;
                break;
            case CMD_ARG_INT | CMD_ARG_NEG_ARGVAL:
                cargs[nb_args].n = -1;
                break;
            case CMD_ARG_INT | CMD_ARG_USE_MARK:
                cargs[nb_args].n = s->b->mark;
                break;
            case CMD_ARG_INT | CMD_ARG_USE_POINT:
                cargs[nb_args].n = s->offset;
                break;
            case CMD_ARG_INT | CMD_ARG_USE_ZERO:
                cargs[nb_args].n = 0;
                break;
            case CMD_ARG_INT | CMD_ARG_USE_BSIZE:
                cargs[nb_args].n = s->b->total_size;
                break;
            case CMD_ARG_INT | CMD_ARG_USE_KEY:
                cargs[nb_args].n = qs->last_key;
                break;
            default:
                /* 'n' and 's' are mandatory: never pass 0/NULL silently */
                cmd_free_strings(owned, nowned);
                return s7_wrong_number_of_args_error(sc, "qe-cmd", args);
            }
            nb_args++;
            continue;
        }

        arg = s7_car(rest);
        rest = s7_cdr(rest);

        switch (type & CMD_ARG_TYPE_MASK) {
        case CMD_ARG_INT:
            cargs[nb_args].n = qe_s7_opt_int(sc, arg, 0, "qe-cmd");
            /* explicit argument of a 'q' argument is negated
               (qescript.c:1226-1227) */
            if (type == (CMD_ARG_INT | CMD_ARG_NEG_ARGVAL))
                cargs[nb_args].n = -cargs[nb_args].n;
            break;
        case CMD_ARG_STRING:
            if (!s7_is_string(arg)) {
                cmd_free_strings(owned, nowned);
                qe_s7_raise(sc, "wrong-type-arg",
                            "qe-cmd: %s: string argument expected, got %s",
                            d->name, s7_object_to_c_string(sc, arg));
            }
            /* the command callback may run arbitrary Scheme code and thus
               move the s7 string: hand over an independent copy */
            owned[nb_args] = qe_strdup(s7_string(arg));
            if (!owned[nb_args]) {
                cmd_free_strings(owned, nowned);
                qe_s7_raise(sc, "out-of-memory", "qe-cmd: out of memory");
            }
            if (nb_args >= nowned)
                nowned = nb_args + 1;
            cargs[nb_args].p = owned[nb_args];
            break;
        default:
            cmd_free_strings(owned, nowned);
            qe_s7_raise(sc, "invalid-command",
                        "qe-cmd: unsupported argument type for command '%s'",
                        d->name);
            break;
        }
        nb_args++;
    }

    if (!s7_is_null(sc, rest)) {
        cmd_free_strings(owned, nowned);
        return s7_wrong_number_of_args_error(sc, "qe-cmd", args);
    }

    /* run the command with the same context bookkeeping as qescript
       (constraint 5.5 of the plan) */
    ec = qs->ec;
    qs->this_cmd_func = d->action.func;
    qs->ec.function = d->name;
    call_func(d->sig, d->action, nb_args, cargs, ctypes);
    qs->ec = ec;
    qs->last_cmd_func = qs->this_cmd_func;
    if (qs->active_window)
        s = qs->active_window;
    qe_check_window(qs, &s);

    cmd_free_strings(owned, nowned);
    return s7_unspecified(sc);
}

/***************************************************************/
/* qe-define-command                                           */
/*
 * A registered Scheme command is a dynamically allocated CmdDef owned by
 * qe.c (qs->cmd_array[i].allocated), its name is allocated as "name\0\0" so
 * that &def->name[strlen + 1] holds the (empty) default bindings and its
 * spec as "spec\0doc\0" so that &def->spec[strlen + 1] is the doc string.
 *
 * CmdDef.val carries the GC registry id of the Scheme procedure; the
 * trampolines below fetch it with qe_s7_gc_get() and call the procedure
 * through qe_s7_call_proc() so that errors are reported like any other
 * Scheme evaluation error.
 */

typedef struct QES7CmdReg {
    char *name;             /* private copy used for lookup / hot reload */
    CmdDef *def;            /* CmdDef registered in qe.c, never freed here */
    int64_t gc_id;          /* GC root holding the Scheme procedure */
} QES7CmdReg;

static QES7CmdReg *cmd_regs;
static int cmd_regs_count;
static int cmd_regs_size;

static QES7CmdReg *cmd_reg_find(const char *name)
{
    int i;

    for (i = 0; i < cmd_regs_count; i++) {
        if (strequal(cmd_regs[i].name, name))
            return &cmd_regs[i];
    }
    return NULL;
}

static QES7CmdReg *cmd_reg_add(const char *name)
{
    QES7CmdReg *reg;

    if (cmd_regs_count >= cmd_regs_size) {
        int n = max_int(cmd_regs_size + 8, 16);
        QES7CmdReg *p = qe_realloc_array(&cmd_regs, n);

        if (!p)
            return NULL;
        cmd_regs = p;
        cmd_regs_size = n;
    }
    reg = &cmd_regs[cmd_regs_count++];
    memset(reg, 0, sizeof(*reg));
    reg->name = qe_strdup(name);
    if (!reg->name) {
        cmd_regs_count--;
        return NULL;
    }
    return reg;
}

/* fetch the Scheme procedure of a registered command */
static s7_pointer cmd_proc(s7_scheme *sc, int id)
{
    s7_pointer proc;

    if (!sc || id <= 0)
        return NULL;
    proc = qe_s7_gc_get(sc, id);
    if (!proc || !s7_is_procedure(proc))
        return NULL;
    return proc;
}

static void cmd_invoke(EditState *s, int id, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = (s && s->qs) ? s->qs : st->qs;
    s7_scheme *sc = st->sc;
    s7_pointer proc, val = NULL;

    if (!st->initialized || !sc)
        return;
    proc = cmd_proc(sc, id);
    if (!proc) {
        if (s)
            put_error(s, "s7: command procedure is gone");
        return;
    }
    qe_s7_call_proc(s, proc, args, "<scheme-command>", &val);
    /* the Scheme command may have closed its window: qs was captured
       before the call and s is revalidated */
    if (qs)
        qe_check_window(qs, &s);
}

/* The six trampolines.  The trailing int is CmdDef.val, i.e. the GC id.
   Short lived temporaries are safe without explicit protection: s7 keeps a
   lag between their creation and the next possible GC (see s7.h). */
static void s7_cmd_ESi(EditState *s, int id)
{
    QES7State *st = qe_s7_state();

    if (!st->sc)
        return;
    cmd_invoke(s, id, s7_nil(st->sc));
}

static void s7_cmd_ESii(EditState *s, int a1, int id)
{
    QES7State *st = qe_s7_state();

    if (!st->sc)
        return;
    cmd_invoke(s, id, s7_list(st->sc, 1, s7_make_integer(st->sc, a1)));
}

static void s7_cmd_ESsi(EditState *s, const char *a1, int id)
{
    QES7State *st = qe_s7_state();

    if (!st->sc)
        return;
    cmd_invoke(s, id, s7_list(st->sc, 1,
                              s7_make_string(st->sc, a1 ? a1 : "")));
}

static void s7_cmd_ESiii(EditState *s, int a1, int a2, int id)
{
    QES7State *st = qe_s7_state();

    if (!st->sc)
        return;
    cmd_invoke(s, id, s7_list(st->sc, 2, s7_make_integer(st->sc, a1),
                              s7_make_integer(st->sc, a2)));
}

static void s7_cmd_ESsii(EditState *s, const char *a1, int a2, int id)
{
    QES7State *st = qe_s7_state();

    if (!st->sc)
        return;
    cmd_invoke(s, id, s7_list(st->sc, 2,
                              s7_make_string(st->sc, a1 ? a1 : ""),
                              s7_make_integer(st->sc, a2)));
}

static void s7_cmd_ESssi(EditState *s, const char *a1, const char *a2, int id)
{
    QES7State *st = qe_s7_state();

    if (!st->sc)
        return;
    cmd_invoke(s, id, s7_list(st->sc, 2,
                              s7_make_string(st->sc, a1 ? a1 : ""),
                              s7_make_string(st->sc, a2 ? a2 : "")));
}

static void cmd_set_action(CmdDef *def, int sig)
{
    def->sig = (CmdSig)sig;
    switch (sig) {
    case CMD_ESi:
        def->action.ESi = s7_cmd_ESi;
        break;
    case CMD_ESii:
        def->action.ESii = s7_cmd_ESii;
        break;
    case CMD_ESsi:
        def->action.ESsi = s7_cmd_ESsi;
        break;
    case CMD_ESiii:
        def->action.ESiii = s7_cmd_ESiii;
        break;
    case CMD_ESsii:
        def->action.ESsii = s7_cmd_ESsii;
        break;
    case CMD_ESssi:
        def->action.ESssi = s7_cmd_ESssi;
        break;
    default:
        def->sig = CMD_void;
        def->action.func = NULL;
        break;
    }
}

/* Validate a user argument spec, append the pseudo argument 'v' and map the
   result to a CmdSig.  Returns 0 on success, a negative error code
   otherwise (see the messages below). */
static int cmd_build_spec(const char *user, char *out, int out_size, int *sigp)
{
    char prefix[8];
    const char *r = user, *argtext;
    CmdArgSpec cas;
    int nprefix = 0, nargs = 0, isstr[2] = { 0, 0 }, ret;

    while (*r == '*' || *r == '#') {
        if (nprefix >= (int)sizeof(prefix) - 1)
            return -1;
        prefix[nprefix++] = *r++;
    }
    prefix[nprefix] = '\0';
    argtext = r;

    while (*r) {
        if ((ret = parse_arg(&r, &cas)) <= 0)
            return -1;              /* not a valid argument definition */
        switch (cas.code_letter) {
        case 'n': case 'N': case 'p': case 'P': case 'q':
        case 'd': case 'm': case 'e': case 'z': case 'k':
            if (nargs >= 2)
                return -2;          /* at most two interactive arguments */
            isstr[nargs++] = 0;
            break;
        case 's':
            if (nargs >= 2)
                return -2;
            isstr[nargs++] = 1;
            break;
        default:
            /* 'v' and '@' are reserved for the bridge itself */
            return -3;
        }
    }

    if (nargs == 0)
        *sigp = CMD_ESi;
    else
    if (nargs == 1)
        *sigp = isstr[0] ? CMD_ESsi : CMD_ESii;
    else
    if (!isstr[0] && !isstr[1])
        *sigp = CMD_ESiii;
    else
    if (isstr[0] && !isstr[1])
        *sigp = CMD_ESsii;
    else
    if (isstr[0] && isstr[1])
        *sigp = CMD_ESssi;
    else
        return -4;                  /* (int string) has no C prototype */

    ret = snprintf(out, out_size, "%s%sv", prefix, argtext);
    if (ret < 0 || ret >= out_size)
        return -5;
    return 0;
}

static s7_pointer g_qe_define_command(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;
    s7_pointer v[6], rest = args, name_arg, proc;
    const char *name, *doc, *spec, *keys, *mode_name;
    ModeDef *mode;
    QES7CmdReg *reg;
    const CmdDef *existing;
    CmdDef *def;
    char *newspec, *newdoc_name = NULL;
    char specbuf[1024];
    int i, sig = CMD_ESi, err, speclen, doclen, addlen;
    int64_t gc_id;

    if (!qs)
        qe_s7_raise(sc, "no-window", "qe-define-command: bridge not initialized");
    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-define-command: interrupted");

    /* s7_define_function_star binds the missing optional arguments to #f */
    for (i = 0; i < 6; i++) {
        v[i] = s7_car(rest);
        rest = s7_cdr(rest);
    }
    name_arg = v[0];
    proc = v[1];

    name = s7_get_name(sc, name_arg, "qe-define-command");
    if (!s7_is_procedure(proc))
        qe_s7_raise(sc, "wrong-type-arg",
                    "qe-define-command: %s: procedure expected, got %s",
                    name, s7_object_to_c_string(sc, proc));

    doc = s7_opt_name(sc, v[2], "qe-define-command");
    spec = s7_opt_name(sc, v[3], "qe-define-command");
    keys = s7_opt_name(sc, v[4], "qe-define-command");
    mode_name = s7_opt_name(sc, v[5], "qe-define-command");
    if (!doc)
        doc = "a command defined in Scheme";
    if (!spec)
        spec = "";

    if (*name == '\0')
        qe_s7_raise(sc, "invalid-command-name",
                    "qe-define-command: empty command name");

    speclen = strlen(spec);
    if (speclen + 8 > (int)sizeof(specbuf))
        qe_s7_raise(sc, "invalid-command-spec",
                    "qe-define-command: %s: argument spec too long", name);

    err = cmd_build_spec(spec, specbuf, sizeof(specbuf), &sig);
    if (err < 0) {
        const char *why =
            err == -2 ? "at most two interactive arguments are supported" :
            err == -3 ? "'v' and '@' are reserved for the bridge" :
            err == -4 ? "the (int string) argument order has no C prototype" :
                        "invalid argument definition";
        qe_s7_raise(sc, "invalid-command-spec",
                    "qe-define-command: %s: %s", name, why);
    }

    mode = cmd_find_mode(sc, mode_name, "qe-define-command");
    /* validate the key sequence before touching any registered command so
       that a failed definition leaves the previous one untouched */
    if (keys && keys_validate(keys) <= 0)
        qe_s7_raise(sc, "invalid-key",
                    "qe-define-command: %s: invalid key sequence '%s'",
                    name, keys);

    reg = cmd_reg_find(name);
    existing = qe_find_cmd(qs, name);
    if (existing && !reg)
        qe_s7_raise(sc, "command-exists",
                    "qe-define-command: command '%s' already exists", name);

    gc_id = qe_s7_gc_hold(sc, proc);
    if (gc_id <= 0)
        qe_s7_raise(sc, "out-of-memory",
                    "qe-define-command: cannot protect the procedure");
    if (gc_id > 0x7FFFFF) {
        qe_s7_gc_release(sc, gc_id);
        qe_s7_raise(sc, "too-many-commands",
                    "qe-define-command: too many Scheme commands");
    }

    doclen = strlen(doc);
    addlen = strlen(specbuf);
    /* "spec\0doc\0" */
    newspec = qe_malloc_array(char, addlen + doclen + 2);
    if (!newspec) {
        qe_s7_gc_release(sc, gc_id);
        qe_s7_raise(sc, "out-of-memory", "qe-define-command: out of memory");
    }
    memcpy(newspec, specbuf, addlen + 1);
    memcpy(newspec + addlen + 1, doc, doclen + 1);

    if (!reg) {
        /* brand new command: "name\0\0" so that the default binding string
           following the name is empty (see the CMD() macros in qe.h) */
        int nlen = strlen(name);

        reg = cmd_reg_add(name);
        if (!reg) {
            qe_free(&newspec);
            qe_s7_gc_release(sc, gc_id);
            qe_s7_raise(sc, "out-of-memory",
                        "qe-define-command: out of memory");
        }
        def = qe_mallocz(CmdDef);
        newdoc_name = qe_malloc_array(char, nlen + 2);
        if (!def || !newdoc_name) {
            qe_free(&newspec);
            qe_free(&newdoc_name);
            qe_free(&reg->name);
            cmd_regs_count--;
            qe_s7_gc_release(sc, gc_id);
            qe_s7_raise(sc, "out-of-memory",
                        "qe-define-command: out of memory");
        }
        memcpy(newdoc_name, name, nlen);
        newdoc_name[nlen] = '\0';
        newdoc_name[nlen + 1] = '\0';   /* empty default bindings */
        def->name = newdoc_name;
        def->spec = newspec;
        def->val = (signed int)gc_id;
        cmd_set_action(def, sig);
        reg->def = def;
        reg->gc_id = gc_id;
        /* register the dynamically allocated CmdDef (qe.c keeps ownership,
           qe_register_commands frees it on exit, not us) */
        if (qe_register_commands(qs, mode, def, -1) < 0) {
            qe_s7_gc_release(sc, gc_id);
            qe_free(&reg->name);
            cmd_regs_count--;
            qe_free(unconst(char **)&def->spec);
            qe_free(unconst(char **)&def->name);
            qe_free(&def);
            qe_s7_raise(sc, "out-of-memory",
                        "qe-define-command: cannot register the command");
        }
    } else {
        /* hot reload: rewrite the spec (and with it the doc string), the
           signature and the trampoline in place.  The CmdDef address never
           changes, so already registered key bindings stay valid. */
        qe_free(unconst(char **)&reg->def->spec);
        reg->def->spec = newspec;
        reg->def->val = (signed int)gc_id;
        cmd_set_action(reg->def, sig);
        qe_s7_gc_release(sc, reg->gc_id);
        reg->gc_id = gc_id;
        def = reg->def;
    }

    if (keys) {
        int res;

        res = qe_register_bindings(qs, mode ? &mode->first_key : &qs->first_key,
                                   name, keys);
        if (res == -3)
            qe_s7_raise(sc, "unknown-command",
                        "qe-define-command: unknown command '%s'", name);
        if (res != 0)
            qe_s7_raise(sc, "invalid-key",
                        "qe-define-command: %s: invalid key sequence '%s'",
                        name, keys);
    }

    return s7_make_symbol(sc, def->name);
}

/***************************************************************/
/* Key bindings                                                */

static s7_pointer g_qe_bind(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;
    EditState *s;
    ModeDef *mode;
    const char *keys, *name, *mode_name;
    int res;

    if (!qs)
        qe_s7_raise(sc, "no-window", "qe-bind: bridge not initialized");
    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-bind: interrupted");
    s = qe_s7_require_window(sc, "qe-bind");
    if (!s)
        return s7_f(sc);

    keys = s7_get_name(sc, s7_car(args), "qe-bind");
    name = s7_get_name(sc, s7_cadr(args), "qe-bind");
    mode_name = s7_opt_name(sc, s7_caddr(args), "qe-bind");
    mode = cmd_find_mode(sc, mode_name, "qe-bind");

    if (keys_validate(keys) <= 0)
        qe_s7_raise(sc, "invalid-key", "qe-bind: invalid key sequence '%s'",
                    keys);
    if (!qe_find_cmd(qs, name))
        qe_s7_raise(sc, "unknown-command", "qe-bind: unknown command '%s'",
                    name);

    res = qe_register_bindings(qs, mode ? &mode->first_key : &qs->first_key,
                               name, keys);
    if (res == -2)
        qe_s7_raise(sc, "invalid-key", "qe-bind: invalid key sequence '%s'",
                    keys);
    if (res != 0)
        qe_s7_raise(sc, "unknown-command", "qe-bind: unknown command '%s'",
                    name);
    return s7_t(sc);
}

static s7_pointer g_qe_unbind(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    EditState *s;
    ModeDef *mode;
    const char *keys, *mode_name;

    if (!st->qs)
        qe_s7_raise(sc, "no-window", "qe-unbind: bridge not initialized");
    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-unbind: interrupted");
    s = qe_s7_require_window(sc, "qe-unbind");
    if (!s)
        return s7_f(sc);

    keys = s7_get_name(sc, s7_car(args), "qe-unbind");
    mode_name = s7_opt_name(sc, s7_cadr(args), "qe-unbind");
    mode = cmd_find_mode(sc, mode_name, "qe-unbind");

    if (keys_validate(keys) <= 0)
        qe_s7_raise(sc, "invalid-key", "qe-unbind: invalid key sequence '%s'",
                    keys);

    /* do_unset_key() only knows about the global key table and about the
       current window's mode table: qe.c's qe_unregister_binding() is static,
       so unbinding an arbitrary mode is not possible here.  Global bindings
       and bindings of the active mode cover the practical cases. */
    if (mode) {
        if (!s->mode || !strequal(mode->name, s->mode->name)) {
            qe_s7_raise(sc, "unsupported-mode",
                        "qe-unbind: can only unbind global keys or keys of"
                        " the current mode (%s)",
                        s->mode && s->mode->name ? s->mode->name : "none");
        }
        do_unset_key(s, keys, 1);
    } else {
        do_unset_key(s, keys, 0);
    }
    return s7_t(sc);
}

static s7_pointer g_qe_key_binding(s7_scheme *sc, s7_pointer args)
{
    QES7State *st = qe_s7_state();
    QEmacsState *qs = st->qs;
    EditState *s;
    ModeDef *mode;
    const char *keys, *mode_name;
    unsigned int parsed[MAX_KEYS];
    const char *p;
    int nb_keys;
    KeyDef *kd;

    if (!qs)
        qe_s7_raise(sc, "no-window", "qe-key-binding: bridge not initialized");
    if (qe_s7_check_interrupt(sc))
        qe_s7_raise(sc, "interrupted", "qe-key-binding: interrupted");
    s = qe_s7_require_window(sc, "qe-key-binding");
    if (!s)
        return s7_f(sc);

    keys = s7_get_name(sc, s7_car(args), "qe-key-binding");
    mode_name = s7_opt_name(sc, s7_cadr(args), "qe-key-binding");
    mode = cmd_find_mode(sc, mode_name, "qe-key-binding");

    p = keys;
    nb_keys = strtokeys(p, parsed, MAX_KEYS, &p);
    if (nb_keys <= 0 || keys_validate(keys) <= 0)
        qe_s7_raise(sc, "invalid-key",
                    "qe-key-binding: invalid key sequence '%s'", keys);

    /* transient bindings first, then the mode fallback chain, then the
       global table: exactly what the key dispatcher uses */
    kd = qe_find_current_binding(qs, parsed, nb_keys,
                                 mode ? mode : s->mode, 1);
    if (!kd || !kd->cmd)
        return s7_f(sc);
    return s7_make_string(sc, kd->cmd->name);
}

/***************************************************************/
/* Registration & lifecycle                                    */

void qe_s7_register_cmd_primitives(QES7State *st)
{
    s7_scheme *sc = st->sc;

    if (!sc)
        return;

    s7_define_function(sc, "qe-cmd", g_qe_cmd, 1, 0, true,
        "(qe-cmd command arg ...) -> unspecified\n\n"
        "Run the QEmacs command COMMAND (a string or a symbol) with the\n"
        "given arguments.  Missing arguments take the default values defined\n"
        "by the command: '(p)' repeats once, '(q)' negates the prefix\n"
        "argument, '(d)'/'m'/'z'/'e'/'k' pass point, mark, 0, the buffer size\n"
        "or the last key.  The '*', '#' spec prefixes are honoured: running a\n"
        "buffer modifying command on a read only buffer raises\n"
        "'read-only-buffer, and a '#' command raises 'invalid-window when the\n"
        "current window is a popup or the minibuffer.  A missing mandatory\n"
        "argument or an extra one raises a wrong-number-of-args error, an\n"
        "unknown command raises 'unknown-command.\n\n"
        "Example: (qe-cmd \"backward-char\" 2) moves two characters left.");

    s7_define_function_star(sc, "qe-define-command", g_qe_define_command,
        "name proc (doc #f) (spec #f) (keys #f) (mode #f)",
        "(qe-define-command name proc [doc] [spec] [keys] [mode]) -> symbol\n\n"
        "Register PROC (a Scheme procedure) as the QEmacs command NAME so that\n"
        "it shows up in M-x completion, can be bound to keys and can be run\n"
        "with qe-cmd.  DOC is the help string, SPEC the interactive argument\n"
        "specification: an optional '*' (buffer modifying) or '#' (needs a\n"
        "regular window) prefix followed by at most two argument letters\n"
        "among n N p P q s d m e z k, e.g. \"*p\" or \"*s{Text: }p\".  PROC is\n"
        "called with one argument per letter, in order.  KEYS binds the\n"
        "command right away, MODE restricts that binding to one mode.\n"
        "Redefining a command updates it in place: the old procedure is\n"
        "released and existing key bindings keep working.  Redefining a name\n"
        "that belongs to a built-in C command raises 'command-exists.");

    s7_define_function_star(sc, "qe-bind", g_qe_bind,
        "keys command (mode #f)",
        "(qe-bind keys command [mode]) -> #t\n\n"
        "Bind the key sequence KEYS (e.g. \"C-c q\" or \"M-x, C-x C-f\") to\n"
        "COMMAND, globally when MODE is omitted or in the key table of the\n"
        "named MODE.  Unlike the qescript global-set-key() helper, which only\n"
        "writes a status line message that a running script can neither see\n"
        "nor handle, qe-bind raises catchable errors: 'invalid-key for a key\n"
        "sequence QEmacs cannot encode, 'unknown-command for a misspelled\n"
        "command name and 'unknown-mode for a misspelled mode name.");

    s7_define_function_star(sc, "qe-unbind", g_qe_unbind,
        "keys (mode #f)",
        "(qe-unbind keys [mode]) -> #t\n\n"
        "Remove the binding of the key sequence KEYS.  Without MODE the\n"
        "global binding is removed, with MODE the binding of the current\n"
        "window's mode when MODE is that mode.  QEmacs only exposes key\n"
        "removal for the global table and for the active mode, so unbinding\n"
        "another mode raises 'unsupported-mode.");

    s7_define_function_star(sc, "qe-key-binding", g_qe_key_binding,
        "keys (mode #f)",
        "(qe-key-binding keys [mode]) -> string or #f\n\n"
        "Return the name of the command bound to the key sequence KEYS,\n"
        "looking in the transient, mode (or MODE) and global key tables, or\n"
        "#f when the sequence is not bound.  An invalid key sequence raises\n"
        "'invalid-key.");
}

void qe_s7_cmd_shutdown(QES7State *st)
{
    s7_scheme *sc = st ? st->sc : NULL;
    int i;

    for (i = 0; i < cmd_regs_count; i++) {
        QES7CmdReg *reg = &cmd_regs[i];

        if (sc && reg->gc_id > 0)
            qe_s7_gc_release(sc, reg->gc_id);
        reg->gc_id = 0;
        qe_free(&reg->name);
    }
    qe_free(&cmd_regs);
    cmd_regs_count = cmd_regs_size = 0;

    /* The CmdDef structures, their "name\0\0" / "spec\0doc\0" strings and
       the KeyDef bindings are owned by qe.c (qs->cmd_array[i].allocated and
       the key tables): never free them here or qe.c would free them again
       in its --free-everything path. */
}
