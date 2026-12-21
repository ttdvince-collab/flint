#include "ui.h"

uint32_t ui_decode(const char **cursor)
{
    const unsigned char *p = (const unsigned char *)*cursor;
    uint32_t code = p[0];
    int extra = code >= 0xf0 ? 3 : code >= 0xe0 ? 2 : code >= 0xc0 ? 1 : 0;
    code &= extra == 3 ? 0x07 : extra == 2 ? 0x0f : extra == 1 ? 0x1f : 0x7f;
    int used = 1;
    for (int i = 1; i <= extra && (p[i] & 0xc0) == 0x80; i++, used++)
        code = code << 6 | (p[i] & 0x3f);
    *cursor += used;
    return code;
}

int ui_encode(uint32_t code, char *out)
{
    if (code < 0x80) {
        out[0] = (char)code;
        return 1;
    }
    if (code < 0x800) {
        out[0] = (char)(0xc0 | code >> 6);
        out[1] = (char)(0x80 | (code & 0x3f));
        return 2;
    }
    if (code < 0x10000) {
        out[0] = (char)(0xe0 | code >> 12);
        out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
        out[2] = (char)(0x80 | (code & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | code >> 18);
    out[1] = (char)(0x80 | ((code >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((code >> 6) & 0x3f));
    out[3] = (char)(0x80 | (code & 0x3f));
    return 4;
}

static const struct glyph *find_glyph(const struct typeface *face, uint32_t code)
{
    int low = 0;
    int high = face->glyph_count - 1;
    while (low <= high) {
        int middle = (low + high) / 2;
        uint32_t found = face->glyphs[middle].code;
        if (found == code)
            return &face->glyphs[middle];
        if (found < code)
            low = middle + 1;
        else
            high = middle - 1;
    }
    return 0;
}

const struct glyph *(*ui_fallback)(const struct typeface *face, uint32_t code);
const unsigned char *ui_fallback_alpha;

const struct glyph *ui_glyph(const struct typeface *face, uint32_t code)
{
    if (code < 0x20 || code == 0xa0)
        code = ' ';
    const struct glyph *glyph = find_glyph(face, code);
    if (!glyph && ui_fallback && code >= 0x100)
        glyph = ui_fallback(face, code);
    if (!glyph)
        glyph = find_glyph(face, 0xfffd);
    return glyph ? glyph : find_glyph(face, '?');
}

int ui_advance(const struct typeface *face, uint32_t code)
{
    return ui_glyph(face, code)->advance;
}

int ui_text_width_n(const struct typeface *face, const char *text, size_t length)
{
    const char *end = text + length;
    int pen = 0;
    while (text < end && *text)
        pen += ui_advance(face, ui_decode(&text));
    return (pen + 32) >> 6;
}

int ui_text_width(const struct typeface *face, const char *text)
{
    return ui_text_width_n(face, text, strlen(text));
}

int ui_line_height(const struct typeface *face)
{
    return (face->ascent + face->descent) * 5 / 4 + 1;
}

uint32_t ui_mix(uint32_t below, uint32_t color, int alpha)
{
    uint32_t a = (uint32_t)alpha;
    uint32_t keep = 256 - a;
    uint32_t rb = (((below & 0xff00ff) * keep + (color & 0xff00ff) * a) >> 8) & 0xff00ff;
    uint32_t g = (((below & 0x00ff00) * keep + (color & 0x00ff00) * a) >> 8) & 0x00ff00;
    return rb | g;
}

static void blend_pixel(struct surface *s, int x, int y, uint32_t color, int alpha)
{
    if (x < 0 || y < 0 || x >= s->width || y >= s->height || alpha <= 0)
        return;
    uint32_t *pixel = s->pixels + (size_t)y * s->pitch + x;
    *pixel = alpha >= 255 ? color : ui_mix(*pixel, color, alpha + (alpha >> 7));
}

static void draw_glyph(struct surface *s, int x, int baseline, const struct glyph *glyph, const unsigned char *alpha,
                       uint32_t color)
{
    const unsigned char *mask =
        glyph->offset & 0x80000000u ? ui_fallback_alpha + (glyph->offset & 0x7fffffffu) : alpha + glyph->offset;
    int left = x + glyph->left;
    int top = baseline + glyph->top;
    for (int row = 0; row < glyph->height; row++) {
        int y = top + row;
        if (y < 0 || y >= s->height)
            continue;
        for (int column = 0; column < glyph->width; column++) {
            int value = mask[row * glyph->width + column];
            if (value)
                blend_pixel(s, left + column, y, color, value);
        }
    }
}

int ui_text_n(struct surface *s, int x, int top, const char *text, size_t length, const struct typeface *face,
              uint32_t color)
{
    const char *end = text + length;
    int pen = x << 6;
    int baseline = top + face->ascent;
    while (text < end && *text) {
        const struct glyph *glyph = ui_glyph(face, ui_decode(&text));
        if (glyph->width)
            draw_glyph(s, (pen + 32) >> 6, baseline, glyph, face->alpha, color);
        pen += glyph->advance;
    }
    return (pen + 32) >> 6;
}

int ui_text(struct surface *s, int x, int top, const char *text, const struct typeface *face, uint32_t color)
{
    return ui_text_n(s, x, top, text, strlen(text), face, color);
}

void ui_text_center(struct surface *s, int x, int top, int width, const char *text, const struct typeface *face,
                    uint32_t color)
{
    ui_text(s, x + (width - ui_text_width(face, text)) / 2, top, text, face, color);
}

size_t ui_fit(const struct typeface *face, const char *text, int width)
{
    const char *cursor = text;
    int pen = 0;
    while (*cursor) {
        const char *next = cursor;
        pen += ui_advance(face, ui_decode(&next));
        if ((pen + 32) >> 6 > width)
            break;
        cursor = next;
    }
    return (size_t)(cursor - text);
}

struct surface ui_clip(const struct surface *s, int x, int y, int w, int h)
{
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    w = x + w > s->width ? s->width - x : w;
    h = y + h > s->height ? s->height - y : h;
    return (struct surface){ s->pixels + (size_t)y * s->pitch + x, w > 0 ? w : 0, h > 0 ? h : 0, s->pitch };
}

void ui_tint(struct surface *s, int x, int y, int w, int h, uint32_t color, int alpha)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > s->width ? s->width : x + w;
    int y1 = y + h > s->height ? s->height : y + h;
    for (int row = y0; row < y1; row++) {
        uint32_t *line = s->pixels + (size_t)row * s->pitch;
        for (int column = x0; column < x1; column++)
            line[column] = ui_mix(line[column], color, alpha);
    }
}

static int corner_coverage(int px, int py, int x, int y, int w, int h, int radius)
{
    int cx = px < x + radius ? x + radius : px >= x + w - radius ? x + w - radius : -1;
    int cy = py < y + radius ? y + radius : py >= y + h - radius ? y + h - radius : -1;
    if (cx < 0 || cy < 0 || radius <= 0)
        return 16;
    int limit = radius * radius * 64;
    int count = 0;
    for (int sy = 0; sy < 4; sy++) {
        int dy = py * 8 + sy * 2 + 1 - cy * 8;
        for (int sx = 0; sx < 4; sx++) {
            int dx = px * 8 + sx * 2 + 1 - cx * 8;
            count += dx * dx + dy * dy <= limit;
        }
    }
    return count;
}

static int rect_coverage(int px, int py, int x, int y, int w, int h, int radius)
{
    if (px < x || py < y || px >= x + w || py >= y + h)
        return 0;
    return corner_coverage(px, py, x, y, w, h, radius);
}

int ui_coverage(int px, int py, int x, int y, int w, int h, int radius)
{
    return rect_coverage(px, py, x, y, w, h, radius);
}

static int limit_radius(int radius, int w, int h)
{
    radius = radius * 2 > w ? w / 2 : radius;
    return radius * 2 > h ? h / 2 : radius;
}

static void round_shape(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color, int alpha)
{
    radius = limit_radius(radius, w, h);
    int y0 = y < 0 ? 0 : y;
    int y1 = y + h > s->height ? s->height : y + h;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > s->width ? s->width : x + w;
    for (int py = y0; py < y1; py++) {
        bool edge_row = py < y + radius || py >= y + h - radius;
        uint32_t *line = s->pixels + (size_t)py * s->pitch;
        for (int px = x0; px < x1; px++) {
            bool edge = edge_row && (px < x + radius || px >= x + w - radius);
            int value = edge ? alpha * corner_coverage(px, py, x, y, w, h, radius) / 16 : alpha;
            if (value >= 255)
                line[px] = color;
            else if (value > 0)
                line[px] = ui_mix(line[px], color, value);
        }
    }
}

void ui_round_rect(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color)
{
    round_shape(s, x, y, w, h, radius, color, 255);
}

void ui_round_tint(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color, int alpha)
{
    round_shape(s, x, y, w, h, radius, color, alpha);
}

void ui_round_frame(struct surface *s, int x, int y, int w, int h, int radius, uint32_t color)
{
    radius = limit_radius(radius, w, h);
    for (int py = y; py < y + h; py++) {
        bool edge_row = py < y + radius + 1 || py >= y + h - radius - 1;
        for (int px = x; px < x + w; px++) {
            if (!edge_row && px > x && px < x + w - 1) {
                px = x + w - 2;
                continue;
            }
            int coverage = rect_coverage(px, py, x, y, w, h, radius) -
                           rect_coverage(px, py, x + 1, y + 1, w - 2, h - 2, radius > 0 ? radius - 1 : 0);
            if (coverage > 0)
                blend_pixel(s, px, py, color, coverage * 255 / 16);
        }
    }
}

void ui_circle(struct surface *s, int x, int y, int diameter, uint32_t color)
{
    round_shape(s, x, y, diameter, diameter, diameter / 2, color, 255);
}

#define SQRT_TABLE 65536

static uint8_t sqrt_table[SQRT_TABLE];
static bool sqrt_ready;

static int slow_isqrt(int value)
{
    int result = 0;
    for (int bit = 1 << 14; bit; bit >>= 1) {
        int trial = result | bit;
        if (trial * trial <= value)
            result = trial;
    }
    return result;
}

static int isqrt(int value)
{
    if (value >= SQRT_TABLE)
        return slow_isqrt(value);
    if (!sqrt_ready) {
        for (int i = 0; i < SQRT_TABLE; i++)
            sqrt_table[i] = (uint8_t)slow_isqrt(i);
        sqrt_ready = true;
    }
    return sqrt_table[value];
}

static int edge_distance(int p, int start, int length, int radius)
{
    if (p < start + radius)
        return (start + radius) * 4 - p * 4 - 2;
    if (p >= start + length - radius)
        return p * 4 + 2 - (start + length - radius) * 4;
    return 0;
}

void ui_shadow(struct surface *s, int x, int y, int w, int h, int radius, int size, int strength, int offset)
{
    int limit = size * 4;
    int top = y + offset;
    for (int py = top - size; py < top + h + size; py++) {
        if (py < 0 || py >= s->height)
            continue;
        int dy = edge_distance(py, top, h, radius);
        bool covered_row = py >= y && py < y + h;
        uint32_t *line = s->pixels + (size_t)py * s->pitch;
        for (int px = x - size; px < x + w + size; px++) {
            if (covered_row && px >= x + radius && px < x + w - radius) {
                px = x + w - radius - 1;
                continue;
            }
            if (px < 0 || px >= s->width)
                continue;
            int dx = edge_distance(px, x, w, radius);
            int distance = (dx && dy ? isqrt(dx * dx + dy * dy) : dx + dy) - radius * 4;
            if (distance >= limit)
                continue;
            distance = distance < 0 ? 0 : distance;
            int fade = limit - distance;
            int alpha = strength * fade / limit * fade / limit;
            line[px] = ui_mix(line[px], 0, alpha);
        }
    }
}

void ui_icon(struct surface *s, int x, int y, const struct icon *icon, uint32_t tint)
{
    for (int row = 0; row < icon->height; row++) {
        int py = y + row;
        if (py < 0 || py >= s->height)
            continue;
        for (int column = 0; column < icon->width; column++) {
            const unsigned char *pixel = icon->pixels + (size_t)(row * icon->width + column) * icon->channels;
            if (icon->channels == 1) {
                blend_pixel(s, x + column, py, tint, pixel[0]);
            } else {
                uint32_t color = (uint32_t)pixel[0] << 16 | (uint32_t)pixel[1] << 8 | pixel[2];
                blend_pixel(s, x + column, py, color, pixel[3]);
            }
        }
    }
}

void ui_field_draw(struct surface *s, int x, int y, int w, const struct ui_field *field, const char *placeholder,
                   bool focused)
{
    if (focused)
        ui_round_tint(s, x - 3, y - 3, w + 6, UI_FIELD_HEIGHT + 6, 10, 0x60a5fa, 110);
    ui_round_rect(s, x, y, w, UI_FIELD_HEIGHT, 8, 0xffffff);
    ui_round_frame(s, x, y, w, UI_FIELD_HEIGHT, 8, focused ? 0x3b82f6 : 0xc8c8cc);
    char shown[UI_FIELD_MAX];
    str_copy(shown, field->text, sizeof(shown));
    if (field->secret) {
        size_t length = strlen(shown);
        for (size_t i = 0; i < length; i++)
            shown[i] = '*';
    }
    if (x < 0 || y < 0 || x + w > s->width || y + UI_FIELD_HEIGHT > s->height)
        return;
    struct surface inside = ui_clip(s, x + 2, y, w - 4, UI_FIELD_HEIGHT);
    if (!shown[0] && !focused) {
        ui_text(&inside, 8, 6, placeholder, &face_ui, 0xa1a1a6);
        return;
    }
    int width = ui_text_width(&face_ui, shown);
    int text_x = width + 16 > inside.width ? inside.width - 12 - width : 8;
    int end = ui_text(&inside, text_x, 6, shown, &face_ui, 0x1d1d1f);
    if (focused)
        gfx_fill(&inside, end + 1, 6, 2, 18, 0x3b82f6);
}

bool ui_field_key(struct ui_field *field, int key)
{
    size_t length = strlen(field->text);
    if (key == '\b') {
        while (length && ((unsigned char)field->text[length - 1] & 0xc0) == 0x80)
            length--;
        if (length)
            length--;
        field->text[length] = 0;
        return true;
    }
    if (key < ' ' || key >= 127 || length + 1 >= UI_FIELD_MAX)
        return false;
    field->text[length] = (char)key;
    field->text[length + 1] = 0;
    return true;
}

void ui_button(struct surface *s, int x, int y, int w, const char *label, bool primary)
{
    if (primary) {
        ui_round_rect(s, x, y, w, UI_FIELD_HEIGHT, 8, 0x2f7cf6);
        ui_text_center(s, x, y + 6, w, label, &face_ui_bold, 0xffffff);
        return;
    }
    ui_round_rect(s, x, y, w, UI_FIELD_HEIGHT, 8, 0xffffff);
    ui_round_frame(s, x, y, w, UI_FIELD_HEIGHT, 8, 0xc0c0c4);
    ui_text_center(s, x, y + 6, w, label, &face_ui, 0x1d1d1f);
}

static int icon_channel(const struct icon *icon, int x, int y, int channel)
{
    return icon->pixels[(y * icon->width + x) * 4 + channel];
}

void ui_icon_scaled(struct surface *s, int x, int y, int size, const struct icon *icon)
{
    if (size <= 1 || icon->channels != 4)
        return;
    for (int row = 0; row < size; row++) {
        int py = y + row;
        if (py < 0 || py >= s->height)
            continue;
        int sy = row * (icon->height - 1) * 256 / (size - 1);
        int y0 = sy >> 8;
        int fy = sy & 255;
        int y1 = y0 + 1 < icon->height ? y0 + 1 : y0;
        for (int column = 0; column < size; column++) {
            int px = x + column;
            if (px < 0 || px >= s->width)
                continue;
            int sx = column * (icon->width - 1) * 256 / (size - 1);
            int x0 = sx >> 8;
            int fx = sx & 255;
            int x1 = x0 + 1 < icon->width ? x0 + 1 : x0;
            int value[4];
            for (int c = 0; c < 4; c++) {
                int top = icon_channel(icon, x0, y0, c) +
                          ((icon_channel(icon, x1, y0, c) - icon_channel(icon, x0, y0, c)) * fx >> 8);
                int bottom = icon_channel(icon, x0, y1, c) +
                             ((icon_channel(icon, x1, y1, c) - icon_channel(icon, x0, y1, c)) * fx >> 8);
                value[c] = top + ((bottom - top) * fy >> 8);
            }
            blend_pixel(s, px, py, (uint32_t)value[0] << 16 | (uint32_t)value[1] << 8 | (uint32_t)value[2], value[3]);
        }
    }
}
