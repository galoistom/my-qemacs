/*
 * Clean, macro-safe embedding API for QEmacs GUI frontends (e.g., Nim + Raylib).
 * Intentionally avoids including qe.h / util.h so KEY_* macros never collide
 * with external GUI libraries like raylib.h.
 */

#ifndef QE_EMBED_H
#define QE_EMBED_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QEmacsState QEmacsState;

/* Font style bits matching color.h */
enum {
    QE_EMBED_FONT_FAMILY_MASK  = 0x0003,
    QE_EMBED_FONT_FAMILY_FIXED = 0x0001,
    QE_EMBED_FONT_FAMILY_SERIF = 0x0002,
    QE_EMBED_FONT_FAMILY_SANS  = 0x0003,
    QE_EMBED_FONT_BOLD         = 0x0010,
    QE_EMBED_FONT_ITALIC       = 0x0020,
    QE_EMBED_FONT_BLINK        = 0x0040,
    QE_EMBED_FONT_UNDERLINE    = 0x0100,
    QE_EMBED_FONT_OVERLINE     = 0x0200,
    QE_EMBED_FONT_LINE_THROUGH = 0x0400,
    QE_EMBED_FONT_BOX          = 0x0800,
    QE_EMBED_FONT_FALLBACK_MASK = 0xff0000,
};

/* Modifier bits matching util.h KEY_STATE_* */
enum {
    QE_EMBED_MOD_SHIFT   = 1,
    QE_EMBED_MOD_META    = 2,
    QE_EMBED_MOD_CONTROL = 4,
    QE_EMBED_MOD_COMMAND = 8,
};

/* Special non-character keys translated into QEmacs KEY_* values */
typedef enum QEEmbedSpecialKey {
    QE_EMBED_KEY_NONE = 0,
    QE_EMBED_KEY_BACKSPACE,
    QE_EMBED_KEY_TAB,
    QE_EMBED_KEY_RET,
    QE_EMBED_KEY_ESC,
    QE_EMBED_KEY_HOME,
    QE_EMBED_KEY_INSERT,
    QE_EMBED_KEY_DELETE,
    QE_EMBED_KEY_END,
    QE_EMBED_KEY_PAGEUP,
    QE_EMBED_KEY_PAGEDOWN,
    QE_EMBED_KEY_UP,
    QE_EMBED_KEY_DOWN,
    QE_EMBED_KEY_RIGHT,
    QE_EMBED_KEY_LEFT,
    QE_EMBED_KEY_F1,
    QE_EMBED_KEY_F2,
    QE_EMBED_KEY_F3,
    QE_EMBED_KEY_F4,
    QE_EMBED_KEY_F5,
    QE_EMBED_KEY_F6,
    QE_EMBED_KEY_F7,
    QE_EMBED_KEY_F8,
    QE_EMBED_KEY_F9,
    QE_EMBED_KEY_F10,
    QE_EMBED_KEY_F11,
    QE_EMBED_KEY_F12,
    QE_EMBED_KEY_QUIT,
    QE_EMBED_KEY_CLOSE,
    QE_EMBED_KEY_EXIT,
} QEEmbedSpecialKey;

/* Mouse event kinds and buttons matching qe.h */
enum {
    QE_EMBED_MOUSE_PRESS   = 1,
    QE_EMBED_MOUSE_RELEASE = 2,
    QE_EMBED_MOUSE_MOTION  = 3,
};

enum {
    QE_EMBED_BTN_LEFT   = 0x0001,
    QE_EMBED_BTN_MIDDLE = 0x0002,
    QE_EMBED_BTN_RIGHT  = 0x0004,
    QE_EMBED_WHEEL_UP   = 0x0008,
    QE_EMBED_WHEEL_DOWN = 0x0010,
};

typedef struct QEEmbedDisplayCallbacks {
    void *user_data;
    int (*on_init)(void *user_data, int *out_width, int *out_height);
    void (*on_close)(void *user_data);
    void (*on_flush)(void *user_data);
    void (*on_invalidate)(void *user_data);
    void (*on_set_clip)(void *user_data, int x, int y, int w, int h);
    void (*on_fill_rect)(void *user_data, int x, int y, int w, int h, uint32_t argb);
    void *(*on_open_font)(void *user_data, int style, int size, int *out_ascent, int *out_descent);
    void (*on_close_font)(void *user_data, void *font_handle);
    void (*on_text_metrics)(void *user_data, void *font_handle,
                            int style, int ascent, int descent,
                            uint32_t *codepoints, int len,
                            int *out_ascent, int *out_descent, int *out_width);
    void (*on_draw_text)(void *user_data, void *font_handle,
                         int style, int ascent, int descent,
                         int x, int y_baseline,
                         uint32_t *codepoints, int len, uint32_t argb);
    void (*on_cursor_at)(void *user_data, int x, int y, int w, int h);
    void (*on_sound_bell)(void *user_data);
    void (*on_set_clipboard)(void *user_data, char *utf8_text);
    char *(*on_get_clipboard)(void *user_data);
    /* Read-only, tightly packed RGBA8 pixels. Treat id as an opaque token
       valid until on_release_picture. Return zero on success. */
    int (*on_draw_picture)(void *user_data, void *id, void *pixels,
                           int width, int height,
                           int dst_x, int dst_y, int dst_w, int dst_h,
                           int src_x, int src_y, int src_w, int src_h);
    void (*on_release_picture)(void *user_data, void *id);
} QEEmbedDisplayCallbacks;

QEmacsState *qe_embed_start(int argc, char **argv, const QEEmbedDisplayCallbacks *cbs);
void qe_embed_stop(QEmacsState *qs);
int qe_embed_poll(QEmacsState *qs, int max_delay_ms);
int qe_embed_should_exit(QEmacsState *qs);
void qe_embed_resize(QEmacsState *qs, int width, int height);
void qe_embed_refresh(QEmacsState *qs);
/* Reload a clean active file; on focus regain also check dirty files for conflicts. */
void qe_embed_check_active_file(QEmacsState *qs, int focus_gained);
/* Call before resizing or refreshing when frontend font metrics change. */
void qe_embed_invalidate_fonts(QEmacsState *qs);
/* Logical size before DPI scaling; zero zoom steps restores the base size. */
int qe_embed_font_size(void);
void qe_embed_zoom_font(int steps);
enum {
    QE_EMBED_FONT_FACE_REGULAR,
    QE_EMBED_FONT_FACE_ITALIC,
    QE_EMBED_FONT_FACE_ICONS,
};
/* Borrowed path, invalidated by a setting change or shutdown; NULL for auto. */
const char *qe_embed_font_file(int face);
unsigned int qe_embed_font_revision(void);
int qe_embed_cursor_trail_ms(void);
int qe_embed_cursor_trail_threshold(void);
int qe_embed_cursor_opacity(void);
void qe_embed_send_char(QEmacsState *qs, uint32_t codepoint, int mods);
void qe_embed_send_special_key(QEmacsState *qs, QEEmbedSpecialKey key, int mods);
void qe_embed_send_mouse(QEmacsState *qs, int ev_kind, int x, int y, int button, int mods);
void qe_embed_cmd_copy(QEmacsState *qs);
void qe_embed_cmd_yank(QEmacsState *qs);

#ifdef __cplusplus
}
#endif

#endif /* QE_EMBED_H */
