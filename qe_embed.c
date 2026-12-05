/*
 * Clean C bridge between QEmacs core and external GUI frontends.
 */

#include "qe.h"
#include "qe_embed.h"
#include "variables.h"

static QEEmbedDisplayCallbacks embed_cbs;
static char *embed_last_clipboard;
static size_t embed_last_clipboard_len;

enum { GUI_FONT_MIN = 8, GUI_FONT_MAX = 36, GUI_FONT_DEFAULT = 15 };
static int gui_font_size = GUI_FONT_DEFAULT;
static int gui_zoom_step = 2;
static int gui_current_font_size = GUI_FONT_DEFAULT;
static char *gui_font_file, *gui_italic_font_file, *gui_icon_font_file;
static unsigned int gui_font_revision;
static int gui_cursor_trail_ms;
static int gui_cursor_trail_threshold = 1;
static int gui_cursor_opacity = 255;

unsigned int qe_embed_font_revision(void)
{
    return gui_font_revision;
}

const char *qe_embed_font_file(int face)
{
    switch (face) {
    case QE_EMBED_FONT_FACE_REGULAR: return gui_font_file;
    case QE_EMBED_FONT_FACE_ITALIC:  return gui_italic_font_file;
    case QE_EMBED_FONT_FACE_ICONS:   return gui_icon_font_file;
    default: return NULL;
    }
}

int qe_embed_cursor_trail_ms(void)
{
    return gui_cursor_trail_ms;
}

int qe_embed_cursor_trail_threshold(void)
{
    return gui_cursor_trail_threshold;
}

int qe_embed_cursor_opacity(void)
{
    return gui_cursor_opacity;
}

int qe_embed_font_size(void)
{
    return gui_current_font_size;
}

void qe_embed_zoom_font(int steps)
{
    int range = GUI_FONT_MAX - GUI_FONT_MIN;

    if (steps == 0) {
        gui_current_font_size = gui_font_size;
    } else {
        steps = clamp_int(steps, -range, range);
        gui_current_font_size = clamp_int(gui_current_font_size + steps * gui_zoom_step,
                                         GUI_FONT_MIN, GUI_FONT_MAX);
    }
}

static QVarType set_gui_number(qe__unused__ EditState *s, VarDef *vp,
                                 void *ptr, const char *str, int num)
{
    int lo = 1, hi = GUI_FONT_MAX - GUI_FONT_MIN;
    long n = num;

    if (ptr == &gui_font_size) {
        lo = GUI_FONT_MIN;
        hi = GUI_FONT_MAX;
    } else if (ptr == &gui_cursor_trail_ms) {
        lo = 0;
        hi = 2000;
    } else if (ptr == &gui_cursor_trail_threshold) {
        lo = 0;
        hi = 32;
    } else if (ptr == &gui_cursor_opacity) {
        lo = 0;
        hi = 255;
    }

    if (str) {
        const char *end;
        n = strtol_c(str, &end, 0);
        if (end == str || *end)
            return VAR_INVALID;
    }
    if (n < lo || n > hi) {
        return VAR_INVALID;
    }
    if (*(int *)ptr != n) {
        *(int *)ptr = (int)n;
        vp->modified = 1;
    }
    if (ptr == &gui_font_size)
        qe_embed_zoom_font(0);
    return VAR_NUMBER;
}

static QVarType set_gui_font_file(qe__unused__ EditState *s, VarDef *vp,
                                  void *ptr, const char *str, qe__unused__ int num)
{
    char **file = ptr;
    char *copy;

    if (!str)
        return VAR_INVALID;
    if (strequal(*file ? *file : "", str))
        return VAR_STRING;
    copy = qe_strdup(str);
    if (!copy)
        return VAR_INVALID;
    qe_free(file);
    *file = copy;
    /* The embed bridge owns these strings, not VarDef.value.ptr. */
    vp->modified = 1;
    gui_font_revision++;
    return VAR_STRING;
}

static VarDef gui_vars[] = {
    G_VAR_F("gui-font-size", gui_font_size, VAR_NUMBER, VAR_RW_SAVE, set_gui_number,
            "Base GUI font size (8-36); setting it also resets the current size." )
    G_VAR_F("gui-font-zoom-step", gui_zoom_step, VAR_NUMBER, VAR_RW_SAVE, set_gui_number,
            "GUI font pixels per zoom step (1-28)." )
    G_VAR("gui-current-font-size", gui_current_font_size, VAR_NUMBER, VAR_RO,
          "Current GUI font size, before display DPI scaling." )
    G_VAR_F("gui-font-file", gui_font_file, VAR_STRING, VAR_RW_SAVE, set_gui_font_file,
            "Regular GUI font file; empty selects a font automatically." )
    G_VAR_F("gui-italic-font-file", gui_italic_font_file, VAR_STRING, VAR_RW_SAVE, set_gui_font_file,
            "Italic GUI font file; empty uses regular text or auto-discovery." )
    G_VAR_F("gui-icon-font-file", gui_icon_font_file, VAR_STRING, VAR_RW_SAVE, set_gui_font_file,
            "GUI icon fallback font file; empty uses the environment or auto-discovery." )
    G_VAR_F("gui-cursor-trail", gui_cursor_trail_ms, VAR_NUMBER, VAR_RW_SAVE, set_gui_number,
            "GUI cursor trail decay duration in milliseconds (0-2000); zero disables it." )
    G_VAR_F("gui-cursor-trail-threshold", gui_cursor_trail_threshold, VAR_NUMBER, VAR_RW_SAVE, set_gui_number,
            "Minimum cursor jump in cells to start a trail (0-32)." )
    G_VAR_F("gui-cursor-opacity", gui_cursor_opacity, VAR_NUMBER, VAR_RW_SAVE, set_gui_number,
            "Opacity of the focused GUI cursor fill (0-255)." )
};

static void do_gui_zoom(qe__unused__ EditState *s, int steps)
{
    qe_embed_zoom_font(steps);
}

static const CmdDef gui_zoom_commands[] = {
    CMD1("gui-zoom-in", "M-[", "Increase the GUI font size", do_gui_zoom, 1)
    CMD1("gui-zoom-out", "M-]", "Decrease the GUI font size", do_gui_zoom, -1)
    CMD1("gui-zoom-reset", "C-0", "Restore the configured GUI font size", do_gui_zoom, 0)
};

/* Register before init.scm so configuration can set variables and bind keys. */
static int qe_embed_register_settings(QEmacsState *qs)
{
    qe_register_variables(qs, gui_vars, countof(gui_vars));
    qe_register_commands(qs, NULL, gui_zoom_commands, countof(gui_zoom_commands));
    return 0;
}

qe_module_init(qe_embed_register_settings);

static int embed_dpy_probe(void)
{
    if (force_tty)
        return 0;
    return 2;
}

static int embed_dpy_init(QEditScreen *s, QEmacsState *qs, int w, int h)
{
    int out_w = w > 0 ? w : 1280;
    int out_h = h > 0 ? h : 800;

    if (embed_cbs.on_init) {
        if (embed_cbs.on_init(embed_cbs.user_data, &out_w, &out_h) < 0)
            return -1;
    }

    s->qs = qs;
    s->priv_data = NULL;
    s->media = CSS_MEDIA_SCREEN;
    s->charset = &charset_utf8;
    s->width = out_w;
    s->height = out_h;
    s->clip_x1 = 0;
    s->clip_y1 = 0;
    s->clip_x2 = out_w;
    s->clip_y2 = out_h;

    /* Ensure default GUI background is opaque (qestyles.h uses COLOR_TRANSPARENT for tty) */
    if (qe_styles[QE_STYLE_DEFAULT].bg_color == COLOR_TRANSPARENT) {
        qe_styles[QE_STYLE_DEFAULT].bg_color = QERGB(0x28, 0x2a, 0x36);
    }
    return 0;
}

static void embed_dpy_close(qe__unused__ QEditScreen *s)
{
    if (embed_cbs.on_close)
        embed_cbs.on_close(embed_cbs.user_data);
    qe_free(&embed_last_clipboard);
    embed_last_clipboard_len = 0;
}

static void embed_dpy_flush(qe__unused__ QEditScreen *s)
{
    if (embed_cbs.on_flush)
        embed_cbs.on_flush(embed_cbs.user_data);
}

static int embed_dpy_is_user_input_pending(qe__unused__ QEditScreen *s)
{
    return 0;
}

static void embed_dpy_fill_rectangle(qe__unused__ QEditScreen *s,
                                     int x, int y, int w, int h, QEColor color)
{
    if (embed_cbs.on_fill_rect) {
        if (color == COLOR_TRANSPARENT)
            color = qe_styles[QE_STYLE_DEFAULT].bg_color;
        embed_cbs.on_fill_rect(embed_cbs.user_data, x, y, w, h, color);
    }
}

static void embed_dpy_xor_rectangle(QEditScreen *s,
                                    int x, int y, int w, int h, QEColor color)
{
    /* Fallback only if dpy_cursor_at is not used */
    embed_dpy_fill_rectangle(s, x, y, w, h, color);
}

static QEFont *embed_dpy_open_font(qe__unused__ QEditScreen *s, int style, int size)
{
    QEFont *font;
    void *handle;
    int ascent = 12, descent = 4;

    if (!embed_cbs.on_open_font)
        return NULL;

    handle = embed_cbs.on_open_font(embed_cbs.user_data, style, size, &ascent, &descent);
    if (!handle)
        return NULL;

    font = qe_mallocz(QEFont);
    if (!font) {
        if (embed_cbs.on_close_font)
            embed_cbs.on_close_font(embed_cbs.user_data, handle);
        return NULL;
    }
    font->ascent = ascent;
    font->descent = descent;
    font->style = style;
    font->size = size;
    font->priv_data = handle;
    return font;
}

static void embed_dpy_close_font(qe__unused__ QEditScreen *s, QEFont **fontp)
{
    if (fontp && *fontp) {
        QEFont *font = *fontp;
        if (embed_cbs.on_close_font && font->priv_data)
            embed_cbs.on_close_font(embed_cbs.user_data, font->priv_data);
        memset(font, 0, sizeof(*font));
        qe_free(fontp);
    }
}

static void embed_dpy_text_metrics(qe__unused__ QEditScreen *s, QEFont *font,
                                   QECharMetrics *metrics,
                                   const char32_t *str, int len)
{
    int ascent = font->ascent;
    int descent = font->descent;
    int width = 0;

    if (embed_cbs.on_text_metrics) {
        embed_cbs.on_text_metrics(embed_cbs.user_data, font->priv_data,
                                  font->style, font->ascent, font->descent,
                                  (uint32_t *)(uintptr_t)str, len,
                                  &ascent, &descent, &width);
    }
    metrics->font_ascent = ascent;
    metrics->font_descent = descent;
    metrics->width = width;
}

static void embed_dpy_draw_text(qe__unused__ QEditScreen *s, QEFont *font,
                                int x, int y, const char32_t *str, int len,
                                QEColor color)
{
    if (embed_cbs.on_draw_text) {
        if (color == COLOR_DEFAULT)
            color = qe_styles[QE_STYLE_DEFAULT].fg_color;
        embed_cbs.on_draw_text(embed_cbs.user_data, font->priv_data,
                               font->style, font->ascent, font->descent,
                               x, y, (uint32_t *)(uintptr_t)str, len, color);
    }
}

static void embed_dpy_set_clip(qe__unused__ QEditScreen *s,
                               int x, int y, int w, int h)
{
    if (embed_cbs.on_set_clip)
        embed_cbs.on_set_clip(embed_cbs.user_data, x, y, w, h);
}

static void embed_dpy_invalidate(qe__unused__ QEditScreen *s)
{
    if (embed_cbs.on_invalidate)
        embed_cbs.on_invalidate(embed_cbs.user_data);
}

static void embed_dpy_cursor_at(qe__unused__ QEditScreen *s,
                                int x, int y, int w, int h)
{
    if (embed_cbs.on_cursor_at)
        embed_cbs.on_cursor_at(embed_cbs.user_data, x, y, w, h);
}

static void embed_dpy_sound_bell(qe__unused__ QEditScreen *s)
{
    if (embed_cbs.on_sound_bell)
        embed_cbs.on_sound_bell(embed_cbs.user_data);
}

static void embed_dpy_selection_activate(QEditScreen *s)
{
    QEmacsState *qs = s->qs;
    EditBuffer *b;
    int size, len;
    char *buf;

    if (!embed_cbs.on_set_clipboard || !qs)
        return;

    b = qs->yank_buffers[qs->yank_current];
    if (!b)
        return;

    size = eb_get_content_size(b);
    buf = qe_malloc_array(char, size + 1);
    if (!buf)
        return;

    len = eb_get_contents(b, buf, size + 1, 0);
    buf[len] = '\0';

    qe_free(&embed_last_clipboard);
    embed_last_clipboard = buf;
    embed_last_clipboard_len = (size_t)len;

    embed_cbs.on_set_clipboard(embed_cbs.user_data, buf);
}

static void embed_dpy_selection_request(QEditScreen *s)
{
    QEmacsState *qs = s->qs;
    const char *clip;
    size_t len;
    EditBuffer *b;

    if (!embed_cbs.on_get_clipboard || !qs)
        return;

    clip = embed_cbs.on_get_clipboard(embed_cbs.user_data);
    if (!clip)
        return;

    len = strlen(clip);
    if (embed_last_clipboard &&
        len == embed_last_clipboard_len &&
        memcmp(embed_last_clipboard, clip, len) == 0) {
        return;
    }

    qe_free(&embed_last_clipboard);
    embed_last_clipboard = qe_malloc_array(char, len + 1);
    if (embed_last_clipboard) {
        memcpy(embed_last_clipboard, clip, len + 1);
        embed_last_clipboard_len = len;
    }

    b = qe_new_yank_buffer(qs, NULL);
    if (b) {
        eb_set_charset(b, &charset_utf8, EOL_UNIX);
        eb_write(b, 0, clip, (int)len);
    }
}

static int embed_dpy_draw_picture(qe__unused__ QEditScreen *s,
                                  int x, int y, int w, int h,
                                  const QEPicture *ip,
                                  int sx, int sy, int sw, int sh, int flags)
{
    /* Only static byte-wise RGBA pictures (legacy QEPicture BGRA32). */
    if (!embed_cbs.on_draw_picture || !(flags & QEBITMAP_DRAW_STATIC)
    ||  ip->format != QEBITMAP_FORMAT_BGRA32 || !ip->data[0]
    ||  ip->width <= 0 || ip->height <= 0
    ||  (int64_t)ip->width * 4 != ip->linesize[0]) {
        return -1;
    }
    return embed_cbs.on_draw_picture(embed_cbs.user_data, (void *)ip, ip->data[0],
                                     ip->width, ip->height, x, y, w, h,
                                     sx, sy, sw, sh);
}

static void embed_dpy_release_picture(qe__unused__ QEditScreen *s,
                                      const QEPicture *ip)
{
    if (embed_cbs.on_release_picture)
        embed_cbs.on_release_picture(embed_cbs.user_data, (void *)ip);
}

static QEDisplay embed_dpy = {
    "raylib", 1, 1,
    embed_dpy_probe,
    embed_dpy_init,
    embed_dpy_close,
    embed_dpy_flush,
    embed_dpy_is_user_input_pending,
    embed_dpy_fill_rectangle,
    embed_dpy_xor_rectangle,
    embed_dpy_open_font,
    embed_dpy_close_font,
    embed_dpy_text_metrics,
    embed_dpy_draw_text,
    embed_dpy_set_clip,
    embed_dpy_selection_activate,
    embed_dpy_selection_request,
    embed_dpy_invalidate,
    embed_dpy_cursor_at,
    NULL, /* dpy_bmp_alloc */
    NULL, /* dpy_bmp_free */
    NULL, /* dpy_bmp_draw */
    NULL, /* dpy_bmp_lock */
    NULL, /* dpy_bmp_unlock */
    embed_dpy_draw_picture,
    NULL, /* dpy_full_screen */
    NULL, /* dpy_describe */
    embed_dpy_sound_bell,
    NULL, /* dpy_suspend */
    qe_dpy_error,
    NULL, /* next */
    embed_dpy_release_picture,
};

QEmacsState *qe_embed_start(int argc, char **argv, const QEEmbedDisplayCallbacks *cbs)
{
    if (cbs)
        embed_cbs = *cbs;
    else
        memset(&embed_cbs, 0, sizeof(embed_cbs));
    return qe_embed_init_state(argc, argv, &embed_dpy);
}

void qe_embed_stop(QEmacsState *qs)
{
    qe_embed_shutdown_state(qs);
    qe_free(&gui_font_file);
    qe_free(&gui_italic_font_file);
    qe_free(&gui_icon_font_file);
}

int qe_embed_poll(QEmacsState *qs, int max_delay_ms)
{
    if (!qs || !qs->up)
        return 1;
    return url_poll(qs->up, max_delay_ms);
}

int qe_embed_should_exit(QEmacsState *qs)
{
    if (!qs || !qs->up)
        return 1;
    return url_exit_requested(qs->up);
}

void qe_embed_resize(QEmacsState *qs, int width, int height)
{
    QEEvent ev1, *ev = qe_event_clear(&ev1);

    if (!qs || !qs->screen || width <= 0 || height <= 0)
        return;

    if (qs->screen->width == width && qs->screen->height == height)
        return;

    qs->screen->width = width;
    qs->screen->height = height;
    qs->screen->clip_x1 = 0;
    qs->screen->clip_y1 = 0;
    qs->screen->clip_x2 = width;
    qs->screen->clip_y2 = height;
    qs->complete_refresh = 1;

    ev->expose_event.type = QE_EXPOSE_EVENT;
    qe_handle_event(qs, ev);
}

void qe_embed_refresh(QEmacsState *qs)
{
    QEEvent ev1, *ev = qe_event_clear(&ev1);
    if (!qs)
        return;
    qs->complete_refresh = 1;
    ev->expose_event.type = QE_EXPOSE_EVENT;
    qe_handle_event(qs, ev);
}

void qe_embed_check_active_file(QEmacsState *qs, int focus_gained)
{
    EditState *s = qs ? qs->active_window : NULL;
    int result;

    if (!s || !s->b || !s->b->filename[0] || (s->flags & (WF_MINIBUF | WF_POPUP))
    ||  qs->key_ctx.grab_key_cb || qs->key_ctx.nb_keys)
        return;
    if (s->b->modified && !focus_gained)
        return;
    result = qe_check_buffer_file(s->b, s->b->modified ? CBF_CHECK : CBF_AUTO_RELOAD);
    if (result == CBF_RELOADED || result == CBF_PROMPT || result == CBF_SAME_CONTENTS)
        qe_display(qs);
}

void qe_embed_invalidate_fonts(QEmacsState *qs)
{
    if (qs && qs->screen)
        free_font_cache(qs->screen);
}

static int translate_mods(int mods)
{
    int state = 0;
    if (mods & QE_EMBED_MOD_SHIFT)
        state |= KEY_STATE_SHIFT;
    if (mods & QE_EMBED_MOD_META)
        state |= KEY_STATE_META;
    if (mods & QE_EMBED_MOD_CONTROL)
        state |= KEY_STATE_CONTROL;
    if (mods & QE_EMBED_MOD_COMMAND)
        state |= KEY_STATE_COMMAND;
    return state;
}

void qe_embed_send_char(QEmacsState *qs, uint32_t codepoint, int mods)
{
    QEEvent ev1, *ev = qe_event_clear(&ev1);
    int key_state;

    if (!qs)
        return;

    key_state = translate_mods(mods);
    /* Printable chars already reflect Shift in codepoint */
    key_state &= ~KEY_STATE_SHIFT;

    ev->key_event.type = QE_KEY_EVENT;
    ev->key_event.shift = key_state;
    ev->key_event.key = get_modified_key((int)codepoint, key_state);
    qe_handle_event(qs, ev);
}

static int translate_special_key(QEEmbedSpecialKey sk)
{
    switch (sk) {
    case QE_EMBED_KEY_BACKSPACE: return KEY_DEL;
    case QE_EMBED_KEY_TAB:       return KEY_TAB;
    case QE_EMBED_KEY_RET:       return KEY_RET;
    case QE_EMBED_KEY_ESC:       return KEY_ESC;
    case QE_EMBED_KEY_HOME:      return KEY_HOME;
    case QE_EMBED_KEY_INSERT:    return KEY_INSERT;
    case QE_EMBED_KEY_DELETE:    return KEY_DELETE;
    case QE_EMBED_KEY_END:       return KEY_END;
    case QE_EMBED_KEY_PAGEUP:    return KEY_PAGEUP;
    case QE_EMBED_KEY_PAGEDOWN:  return KEY_PAGEDOWN;
    case QE_EMBED_KEY_UP:        return KEY_UP;
    case QE_EMBED_KEY_DOWN:      return KEY_DOWN;
    case QE_EMBED_KEY_RIGHT:     return KEY_RIGHT;
    case QE_EMBED_KEY_LEFT:      return KEY_LEFT;
    case QE_EMBED_KEY_F1:        return KEY_F1;
    case QE_EMBED_KEY_F2:        return KEY_F2;
    case QE_EMBED_KEY_F3:        return KEY_F3;
    case QE_EMBED_KEY_F4:        return KEY_F4;
    case QE_EMBED_KEY_F5:        return KEY_F5;
    case QE_EMBED_KEY_F6:        return KEY_F6;
    case QE_EMBED_KEY_F7:        return KEY_F7;
    case QE_EMBED_KEY_F8:        return KEY_F8;
    case QE_EMBED_KEY_F9:        return KEY_F9;
    case QE_EMBED_KEY_F10:       return KEY_F10;
    case QE_EMBED_KEY_F11:       return KEY_F11;
    case QE_EMBED_KEY_F12:       return KEY_F12;
    case QE_EMBED_KEY_QUIT:      return KEY_QUIT;
    case QE_EMBED_KEY_CLOSE:     return KEY_CLOSE;
    case QE_EMBED_KEY_EXIT:      return KEY_EXIT;
    default:                     return KEY_NONE;
    }
}

void qe_embed_send_special_key(QEmacsState *qs, QEEmbedSpecialKey key, int mods)
{
    QEEvent ev1, *ev = qe_event_clear(&ev1);
    int qkey, key_state;

    if (!qs)
        return;

    qkey = translate_special_key(key);
    if (qkey == KEY_NONE)
        return;

    key_state = translate_mods(mods);
    ev->key_event.type = QE_KEY_EVENT;
    ev->key_event.shift = key_state;
    ev->key_event.key = get_modified_key(qkey, key_state);
    qe_handle_event(qs, ev);
}

void qe_embed_send_mouse(QEmacsState *qs, int ev_kind, int x, int y, int button, int mods)
{
    QEEvent ev1, *ev = qe_event_clear(&ev1);

    if (!qs)
        return;

    switch (ev_kind) {
    case QE_EMBED_MOUSE_PRESS:
        ev->button_event.type = QE_BUTTON_PRESS_EVENT;
        ev->button_event.shift = translate_mods(mods);
        ev->button_event.x = x;
        ev->button_event.y = y;
        ev->button_event.button = button;
        break;
    case QE_EMBED_MOUSE_RELEASE:
        ev->button_event.type = QE_BUTTON_RELEASE_EVENT;
        ev->button_event.shift = translate_mods(mods);
        ev->button_event.x = x;
        ev->button_event.y = y;
        ev->button_event.button = button;
        break;
    case QE_EMBED_MOUSE_MOTION:
        ev->motion_event.type = QE_MOTION_EVENT;
        ev->motion_event.shift = translate_mods(mods);
        ev->motion_event.x = x;
        ev->motion_event.y = y;
        break;
    default:
        return;
    }
    qe_handle_event(qs, ev);
}

void qe_embed_cmd_copy(QEmacsState *qs)
{
    if (!qs || !qs->active_window)
        return;
    do_copy_region(qs->active_window);
    qe_display(qs);
}

void qe_embed_cmd_yank(QEmacsState *qs)
{
    if (!qs || !qs->active_window)
        return;
    do_yank(qs->active_window);
    qe_display(qs);
}
