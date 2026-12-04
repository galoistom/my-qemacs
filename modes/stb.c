/*
 * QEmacs graphics mode for image files
 *
 * Copyright (c) 2017-2024 Charlie Gordon.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qe.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ASSERT(x)
#define STBI_NO_THREAD_LOCALS
#undef malloc
#undef realloc
#undef free
/* git commit d90462ef3124a9d019f7759edb2ba9256209f257 */
/* merged from 9d7a768 and b42009b */
#include "stb_image.h"

/*----------------------------------------------------------------*/

static ModeDef stb_mode;

typedef struct ImageState {
    QEModeData base;

    QEPicture pic;

    void *stb_image;
    int stb_channels;
    int attempted;
    unsigned int file_load_count;

} ImageState;

/*----------------*/

static inline ImageState *image_get_state(EditState *e, int status)
{
    return qe_get_buffer_mode_data(e->b, &stb_mode, status ? e : NULL);
}

static void image_display(EditState *s) {
    ImageState *ms = image_get_state(s, 0);
    QEColor col = qe_styles[QE_STYLE_GUTTER].bg_color;

    if (s->display_invalid) {
        /* The background must also be painted under transparent pixels. */
        fill_rectangle(s->screen, s->xleft, s->ytop, s->width, s->height, col);
        if (ms && ms->stb_image && s->width > 0 && s->height > 0) {
            int yfactor = s->screen->dpy.yfactor;
            int w = ms->pic.width;
            int h = (ms->pic.height + yfactor - 1) / yfactor;
            int scale = s->width == s->cols ? 1 : 4;
            int max_w = min_int(s->width, w * scale);
            int max_h = min_int(s->height, h * scale);

            if ((int64_t)max_w * h <= (int64_t)max_h * w) {
                h = max_int(1, (int64_t)h * max_w / w);
                w = max_w;
            } else {
                w = max_int(1, (int64_t)w * max_h / h);
                h = max_h;
            }
            int result = qe_draw_picture(s->screen,
                                         s->xleft + (s->width - w) / 2,
                                         s->ytop + (s->height - h) / 2, w, h,
                                         &ms->pic, 0, 0, ms->pic.width, ms->pic.height,
                                         QEBITMAP_DRAW_STATIC, QERGB(128, 128, 128));
            if (s->qs->active_window == s) {
                if (result == 2) {
                    put_status(s, "Could not display image: %s", s->b->filename);
                } else {
                    put_status(s, "%dx%dx%d",
                               ms->pic.width, ms->pic.height, ms->stb_channels * 8);
                }
            }
        }
        s->display_invalid = 0;
    }
    if (s->qs->active_window == s) {
        /* Update cursor */
        int xc = s->xleft;
        int yc = s->ytop;
        int w = s->char_width;
        int h = s->line_height;
        if (s->screen->dpy.dpy_cursor_at) {
            /* hardware cursor */
            s->screen->dpy.dpy_cursor_at(s->screen, xc, yc, w, h);
        } else {
            xor_rectangle(s->screen, xc, yc, w, h, QERGB(0xFF, 0xFF, 0xFF));
        }
    }
}

static void image_mode_free(EditBuffer *b, void *state) {
    ImageState *ms = state;
    QEditScreen *screen = b->qs->screen;

    if (ms->stb_image) {
        if (screen && screen->dpy.dpy_release_picture)
            screen->dpy.dpy_release_picture(screen, &ms->pic);
        stbi_image_free(ms->stb_image);
        ms->stb_image = NULL;
        ms->pic.data[0] = NULL;
    }
}

static void image_display_hook(EditState *s) {
    ImageState *ms = image_get_state(s, 0);

    if (ms && (!ms->attempted || ms->file_load_count != s->b->file_load_count)) {
        image_mode_free(s->b, ms);
        ms->attempted = 1;
        ms->file_load_count = s->b->file_load_count;
        ms->stb_image = stbi_load(s->b->filename, &ms->pic.width,
                                  &ms->pic.height, &ms->stb_channels, 4);
        if (ms->stb_image) {
            /* In the legacy QEPicture conversion, BGRA32 means R,G,B,A
               bytes; RGBA32 holds native QEColor integers instead. */
            ms->pic.format = QEBITMAP_FORMAT_BGRA32;
            ms->pic.data[0] = ms->stb_image;
            ms->pic.linesize[0] = ms->pic.width * 4;
        } else {
            put_error(s, "Could not decode image: %s", s->b->filename);
        }
    }
    edit_invalidate(s, 1);
}

static ModeDef stb_mode = {
    .name = "Image file",
    .alt_name = "stb",
    .extensions = "bmp|ico|jpg|jpeg|png|tga|psd|gif|hdr|pic|pnm|ppm|pgm",
    .buffer_instance_size = sizeof(ImageState),
    .mode_free = image_mode_free,
    .display_hook = image_display_hook,
    .display = image_display,
};

static int stb_init(QEmacsState *qs)
{
    qe_register_mode(qs, &stb_mode, MODEF_VIEW);
    return 0;
}

qe_module_init(stb_init);
