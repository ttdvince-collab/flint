#include <flint/common.h>

static int clip(struct surface *s, int *x, int *y, int *w, int *h)
{
    if (*x < 0) {
        *w += *x;
        *x = 0;
    }
    if (*y < 0) {
        *h += *y;
        *y = 0;
    }
    if (*x + *w > s->width)
        *w = s->width - *x;
    if (*y + *h > s->height)
        *h = s->height - *y;
    return *w > 0 && *h > 0;
}

void gfx_fill(struct surface *s, int x, int y, int w, int h, uint32_t color)
{
    if (!clip(s, &x, &y, &w, &h))
        return;
    for (int row = y; row < y + h; row++) {
        uint32_t *line = s->pixels + row * s->pitch;
        for (int column = x; column < x + w; column++)
            line[column] = color;
    }
}

void gfx_frame(struct surface *s, int x, int y, int w, int h, uint32_t color)
{
    gfx_fill(s, x, y, w, 1, color);
    gfx_fill(s, x, y + h - 1, w, 1, color);
    gfx_fill(s, x, y, 1, h, color);
    gfx_fill(s, x + w - 1, y, 1, h, color);
}

void gfx_char(struct surface *s, int x, int y, char c, uint32_t color, int scale)
{
    const unsigned char *glyph = flint_font[(unsigned char)c & 0x7f];
    int fast = scale == 1 && x >= 0 && y >= 0 && x + FONT_WIDTH <= s->width && y + FONT_HEIGHT <= s->height;
    for (int row = 0; row < FONT_HEIGHT; row++) {
        uint32_t *line = s->pixels + (y + row) * s->pitch + x;
        for (int column = 0; column < FONT_WIDTH; column++) {
            if (!(glyph[row] & (0x80 >> column)))
                continue;
            if (fast)
                line[column] = color;
            else
                gfx_fill(s, x + column * scale, y + row * scale, scale, scale, color);
        }
    }
}

void gfx_text(struct surface *s, int x, int y, const char *text, uint32_t color, int scale)
{
    for (; *text; text++, x += FONT_WIDTH * scale)
        gfx_char(s, x, y, *text, color, scale);
}

static uint32_t blend(uint32_t background, int gray, int alpha)
{
    uint32_t result = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        int channel = (background >> shift) & 0xff;
        channel = (channel * (255 - alpha) + gray * alpha) / 255;
        result |= (uint32_t)channel << shift;
    }
    return result;
}

void gfx_image(struct surface *s, int x, int y, const struct flint_image *image)
{
    for (int row = 0; row < image->height; row++) {
        int py = y + row;
        if (py < 0 || py >= s->height)
            continue;
        for (int column = 0; column < image->width; column++) {
            int px = x + column;
            if (px < 0 || px >= s->width)
                continue;
            const unsigned char *pixel = image->pixels + (row * image->width + column) * 2;
            if (!pixel[0])
                continue;
            uint32_t *target = s->pixels + py * s->pitch + px;
            *target = blend(*target, pixel[1], pixel[0]);
        }
    }
}

void gfx_color_image(struct surface *s, int x, int y, const struct flint_color_image *image)
{
    for (int row = 0; row < image->height; row++) {
        int py = y + row;
        if (py < 0 || py >= s->height)
            continue;
        for (int column = 0; column < image->width; column++) {
            int px = x + column;
            const unsigned char *pixel = image->rgba + (row * image->width + column) * 4;
            if (px < 0 || px >= s->width || !pixel[3])
                continue;
            uint32_t *target = s->pixels + py * s->pitch + px;
            uint32_t result = 0;
            for (int shift = 16, i = 0; i < 3; shift -= 8, i++) {
                int below = (*target >> shift) & 0xff;
                int channel = (below * (255 - pixel[3]) + pixel[i] * pixel[3]) / 255;
                result |= (uint32_t)channel << shift;
            }
            *target = result;
        }
    }
}

static int mix(int a, int b, int step, int steps)
{
    return a + (b - a) * step / steps;
}

void gfx_gradient(struct surface *s, int x, int y, int w, int h, uint32_t top, uint32_t bottom)
{
    for (int row = 0; row < h; row++) {
        uint32_t color = 0;
        for (int shift = 0; shift < 24; shift += 8)
            color |= (uint32_t)mix((top >> shift) & 0xff, (bottom >> shift) & 0xff, row, h) << shift;
        gfx_fill(s, x, y + row, w, 1, color);
    }
}
