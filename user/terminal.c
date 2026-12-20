#include "terminal.h"
#include "ui.h"

#define TERM_LINES 400
#define DEFAULT_COLOR 255
#define FOREGROUND 0xe4e6eb
#define PADDING 12
#define ROW_HEIGHT 18

struct cell {
    uint32_t code;
    uint8_t fg;
    uint8_t bg;
};

enum parse_state { TEXT, ESCAPE, CSI };

static const uint32_t palette[16] = {
    0x3b3f4a, 0xff6b6b, 0x8ce99a, 0xffd43b, 0x74c0fc, 0xda77f2, 0x66d9e8, 0xe4e6eb,
    0x868e96, 0xff8787, 0xb2f2bb, 0xffe066, 0xa5d8ff, 0xe599f7, 0x99e9f2, 0xffffff,
};

static struct cell lines[TERM_LINES][TERM_COLS];
static int line_count = 1;
static int column;
static uint8_t foreground = DEFAULT_COLOR;
static uint8_t background = DEFAULT_COLOR;
static enum parse_state state;
static int params[4];
static int param_count;
static uint32_t pending_code;
static int pending_bytes;

int terminal_cell_width(void)
{
    return (ui_advance(&face_mono, 'M') + 32) >> 6;
}

int terminal_pixel_width(void)
{
    return TERM_COLS * terminal_cell_width() + PADDING * 2;
}

int terminal_pixel_height(int rows)
{
    return rows * ROW_HEIGHT + PADDING * 2;
}

void terminal_clear(void)
{
    memset(lines, 0, sizeof(lines));
    line_count = 1;
    column = 0;
}

static void new_line(void)
{
    column = 0;
    if (line_count < TERM_LINES) {
        line_count++;
        return;
    }
    memmove(lines[0], lines[1], sizeof(lines[0]) * (TERM_LINES - 1));
    memset(lines[TERM_LINES - 1], 0, sizeof(lines[0]));
}

static void put_code(uint32_t code)
{
    if (column >= TERM_COLS)
        new_line();
    lines[line_count - 1][column++] = (struct cell){ code, foreground, background };
}

static void apply_style(int code)
{
    if (code == 0) {
        foreground = DEFAULT_COLOR;
        background = DEFAULT_COLOR;
    } else if (code >= 30 && code <= 37) {
        foreground = (uint8_t)(code - 30);
    } else if (code >= 90 && code <= 97) {
        foreground = (uint8_t)(code - 90 + 8);
    } else if (code >= 40 && code <= 47) {
        background = (uint8_t)(code - 40);
    } else if (code >= 100 && code <= 107) {
        background = (uint8_t)(code - 100 + 8);
    } else if (code == 39) {
        foreground = DEFAULT_COLOR;
    } else if (code == 49) {
        background = DEFAULT_COLOR;
    }
}

static void parse_csi(char c)
{
    if (c >= '0' && c <= '9') {
        if (param_count == 0)
            param_count = 1;
        params[param_count - 1] = params[param_count - 1] * 10 + (c - '0');
        return;
    }
    if (c == ';') {
        if (param_count < 4)
            params[param_count++] = 0;
        return;
    }
    if (c == 'm') {
        if (param_count == 0)
            apply_style(0);
        for (int i = 0; i < param_count; i++)
            apply_style(params[i]);
    }
    state = TEXT;
}

static void feed_utf8(unsigned char c)
{
    if (pending_bytes && (c & 0xc0) == 0x80) {
        pending_code = pending_code << 6 | (c & 0x3f);
        if (--pending_bytes == 0)
            put_code(pending_code);
        return;
    }
    pending_bytes = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
    pending_code = c & (c >= 0xf0 ? 0x07 : c >= 0xe0 ? 0x0f : 0x1f);
}

static void feed_char(char c)
{
    switch (state) {
    case ESCAPE:
        state = c == '[' ? CSI : TEXT;
        param_count = 0;
        memset(params, 0, sizeof(params));
        return;
    case CSI:
        parse_csi(c);
        return;
    case TEXT:
        break;
    }
    unsigned char byte = (unsigned char)c;
    if (byte >= 0x80) {
        feed_utf8(byte);
        return;
    }
    pending_bytes = 0;
    if (c == 0x1b)
        state = ESCAPE;
    else if (c == '\n')
        new_line();
    else if (c == '\t')
        do
            put_code(' ');
        while (column % 4);
    else if (c >= ' ')
        put_code((uint32_t)c);
}

void terminal_feed(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++)
        feed_char(text[i]);
}

static uint32_t color_of(uint8_t index, uint32_t fallback)
{
    return index == DEFAULT_COLOR ? fallback : palette[index & 15];
}

static void draw_row(struct surface *s, int x, int y, const struct cell *row)
{
    int cell = terminal_cell_width();
    for (int i = 0; i < TERM_COLS; i++) {
        if (!row[i].code)
            continue;
        int px = x + i * cell;
        if (row[i].bg != DEFAULT_COLOR)
            gfx_fill(s, px, y, cell, ROW_HEIGHT, color_of(row[i].bg, 0));
        if (row[i].code == ' ')
            continue;
        char text[4];
        int length = ui_encode(row[i].code, text);
        bool bright = row[i].fg != DEFAULT_COLOR && row[i].fg >= 8;
        ui_text_n(s, px, y + 1, text, (size_t)length, bright ? &face_mono_bold : &face_mono,
                  color_of(row[i].fg, FOREGROUND));
    }
}

void terminal_draw(struct surface *s, int x, int y, int w, int h, const char *input)
{
    (void)w;
    int visible = (h - PADDING * 2) / ROW_HEIGHT - 1;
    if (visible < 1)
        return;
    int first = line_count > visible ? line_count - visible : 0;
    int row_y = y + PADDING;
    for (int i = first; i < line_count; i++, row_y += ROW_HEIGHT)
        draw_row(s, x + PADDING, row_y, lines[i]);
    int prompt_y = y + PADDING + visible * ROW_HEIGHT + 1;
    int text_x = ui_text(s, x + PADDING, prompt_y, "flint \xe2\x80\xba ", &face_mono_bold, palette[10]);
    int caret_x = ui_text(s, text_x, prompt_y, input, &face_mono, FOREGROUND);
    if (uptime_ms() / 500 % 2 == 0)
        gfx_fill(s, caret_x + 1, prompt_y, 2, ROW_HEIGHT - 2, 0x74c0fc);
}
