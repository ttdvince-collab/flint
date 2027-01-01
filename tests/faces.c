#include "ui.h"

/* Every letter is a solid block, which is enough to test layout and clicks. */
static const unsigned char ink[40 * 60] = { [0 ... 2399] = 255 };
#define GLYPH(size) { 0, 0, -(size) * 3 / 4, (size) / 2, (size) * 3 / 4, (size) * 38, 0 }
#define FACE(name, size) \
    static struct glyph name##_glyphs[95] = { [0 ... 94] = GLYPH(size) }; \
    __attribute__((constructor)) static void name##_init(void) \
    { \
        for (int i = 0; i < 95; i++) \
            name##_glyphs[i].code = (uint32_t)(32 + i); \
    } \
    const struct typeface name = { size, (size) * 3 / 4, (size) / 4, 95, name##_glyphs, ink };
FACE(face_ui, 14)
FACE(face_ui_bold, 14)
FACE(face_small, 12)
FACE(face_h1, 28)
FACE(face_h2, 21)
FACE(face_large, 24)
FACE(face_display, 44)
FACE(face_text17, 17)
FACE(face_text21, 21)
FACE(face_mono, 13)
const struct icon icon_save = { 0 };
const unsigned char flint_font[128][16];
