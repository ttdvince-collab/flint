#include "terminal.h"

#define TERM_LINES 400
#define DEFAULT_COLOR 255
#define FOREGROUND 0xd8dee9
#define BACKGROUND 0x1b1f27

struct cell {
    char ch;
    uint8_t fg;
    uint8_t bg;
};

enum parse_state { TEXT, ESCAPE, CSI };

static const uint32_t palette[16] = {
    0x2e3440, 0xe06c75, 0x98c379, 0xe5c07b, 0x61afef, 0xc678dd, 0x56b6c2, 0xd8dee9,
    0x5c6370, 0xff7b86, 0xb5e890, 0xffd479, 0x82c4ff, 0xdf9cf2, 0x7fd8e2, 0xffffff,
};

static struct cell lines[TERM_LINES][TERM_COLS];
static int line_count = 1;
static int column;
static uint8_t foreground = DEFAULT_COLOR;
static uint8_t background = DEFAULT_COLOR;
static enum parse_state state;
static int params[4];
static int param_count;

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

static void put_char(char c)
{
    if (column >= TERM_COLS)
        new_line();
    lines[line_count - 1][column++] = (struct cell){ c, foreground, background };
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
    if (c == 0x1b)
        state = ESCAPE;
    else if (c == '\n')
        new_line();
    else if (c == '\t')
        do
            put_char(' ');
        while (column % 4);
    else if (c >= ' ')
        put_char(c);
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
    for (int i = 0; i < TERM_COLS; i++) {
        if (!row[i].ch)
            continue;
        int px = x + i * FONT_WIDTH;
        if (row[i].bg != DEFAULT_COLOR)
            gfx_fill(s, px, y, FONT_WIDTH, FONT_HEIGHT, color_of(row[i].bg, BACKGROUND));
        if (row[i].ch != ' ')
            gfx_char(s, px, y, row[i].ch, color_of(row[i].fg, FOREGROUND), 1);
    }
}

void terminal_draw(struct surface *s, int x, int y, int w, int h, const char *input)
{
    gfx_fill(s, x, y, w, h, BACKGROUND);
    int visible = (h - 8) / FONT_HEIGHT - 1;
    if (visible < 1)
        return;
    int first = line_count > visible ? line_count - visible : 0;
    int row_y = y + 4;
    for (int i = first; i < line_count; i++, row_y += FONT_HEIGHT)
        draw_row(s, x + 6, row_y, lines[i]);
    int prompt_y = y + 4 + visible * FONT_HEIGHT;
    gfx_text(s, x + 6, prompt_y, "flint>", palette[11], 1);
    gfx_text(s, x + 6 + 7 * FONT_WIDTH, prompt_y, input, FOREGROUND, 1);
    int caret_x = x + 6 + (7 + (int)strlen(input)) * FONT_WIDTH;
    if (uptime_ms() / 500 % 2 == 0)
        gfx_fill(s, caret_x, prompt_y + 2, FONT_WIDTH, FONT_HEIGHT - 4, FOREGROUND);
}
