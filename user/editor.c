#include "editor.h"

#define PAD 14
#define ROW 19
#define GUTTER 40
#define MAX_TEXT (1024 * 1024)

static int cell_width(void)
{
    return (ui_advance(&face_mono, 'M') + 32) >> 6;
}

static int text_left(const struct editor *e)
{
    return PAD + (e->numbers ? GUTTER : 0);
}

static int visible_rows(const struct editor *e)
{
    return (e->height - PAD * 2) / ROW;
}

static bool reserve(struct editor *e, size_t needed)
{
    if (needed <= e->capacity)
        return true;
    size_t grown = e->capacity ? e->capacity * 2 : 4096;
    while (grown < needed)
        grown *= 2;
    char *bigger = realloc(e->text, grown);
    if (!bigger)
        return false;
    e->text = bigger;
    e->capacity = grown;
    return true;
}

bool editor_set(struct editor *e, const char *text, size_t length)
{
    if (length >= MAX_TEXT || !reserve(e, length + 1))
        return false;
    memcpy(e->text, text, length);
    e->length = length;
    e->caret = 0;
    e->top_row = 0;
    e->edited = false;
    return true;
}

static bool continues(const struct editor *e, size_t index)
{
    return ((unsigned char)e->text[index] & 0xc0) == 0x80;
}

static size_t line_start(const struct editor *e, size_t index)
{
    while (index && e->text[index - 1] != '\n')
        index--;
    return index;
}

static size_t line_end(const struct editor *e, size_t index)
{
    while (index < e->length && e->text[index] != '\n')
        index++;
    return index;
}

static int row_of(const struct editor *e, size_t index)
{
    int row = 0;
    for (size_t i = 0; i < index; i++)
        row += e->text[i] == '\n';
    return row;
}

static size_t index_of_row(const struct editor *e, int row)
{
    size_t index = 0;
    while (row > 0 && index < e->length) {
        if (e->text[index++] == '\n')
            row--;
    }
    return index;
}

static int columns_between(const struct editor *e, size_t from, size_t to)
{
    int columns = 0;
    for (size_t i = from; i < to; i++)
        columns += !continues(e, i);
    return columns;
}

static size_t previous_character(const struct editor *e, size_t index)
{
    if (!index)
        return 0;
    index--;
    while (index && continues(e, index))
        index--;
    return index;
}

static size_t next_character(const struct editor *e, size_t index)
{
    if (index >= e->length)
        return e->length;
    index++;
    while (index < e->length && continues(e, index))
        index++;
    return index;
}

static size_t advance_columns(const struct editor *e, size_t from, int columns)
{
    size_t end = line_end(e, from);
    size_t index = from;
    while (index < end && columns-- > 0)
        index = next_character(e, index);
    return index > end ? end : index;
}

static void keep_caret_visible(struct editor *e)
{
    int row = row_of(e, e->caret);
    if (row < e->top_row)
        e->top_row = row;
    if (row >= e->top_row + visible_rows(e))
        e->top_row = row - visible_rows(e) + 1;
}

static void insert(struct editor *e, const char *bytes, size_t count)
{
    if (e->length + count >= MAX_TEXT || !reserve(e, e->length + count + 1))
        return;
    memmove(e->text + e->caret + count, e->text + e->caret, e->length - e->caret);
    memcpy(e->text + e->caret, bytes, count);
    e->length += count;
    e->caret += count;
    e->edited = true;
}

static void insert_line(struct editor *e)
{
    char line[65] = "\n";
    size_t count = 1;
    size_t start = line_start(e, e->caret);
    while (e->indent && count < sizeof(line) && start + count - 1 < e->caret && e->text[start + count - 1] == ' ')
        line[count++] = ' ';
    insert(e, line, count);
}

static void erase(struct editor *e, size_t from, size_t to)
{
    if (to <= from)
        return;
    memmove(e->text + from, e->text + to, e->length - to);
    e->length -= to - from;
    e->caret = from;
    e->edited = true;
}

static void move_rows(struct editor *e, int rows)
{
    int column = columns_between(e, line_start(e, e->caret), e->caret);
    int row = row_of(e, e->caret) + rows;
    e->caret = advance_columns(e, index_of_row(e, row < 0 ? 0 : row), column);
}

void editor_key(struct editor *e, int key)
{
    if (key >= ' ' && key < 127) {
        char c = (char)key;
        insert(e, &c, 1);
    } else if (key == '\n') {
        insert_line(e);
    } else if (key == '\t') {
        insert(e, "    ", 4);
    } else if (key == '\b') {
        erase(e, previous_character(e, e->caret), e->caret);
    } else if (key == KEY_DELETE) {
        erase(e, e->caret, next_character(e, e->caret));
    } else if (key == KEY_LEFT) {
        e->caret = previous_character(e, e->caret);
    } else if (key == KEY_RIGHT) {
        e->caret = next_character(e, e->caret);
    } else if (key == KEY_UP) {
        move_rows(e, -1);
    } else if (key == KEY_DOWN) {
        move_rows(e, 1);
    } else if (key == KEY_HOME) {
        e->caret = line_start(e, e->caret);
    } else if (key == KEY_END) {
        e->caret = line_end(e, e->caret);
    } else if (key == KEY_PAGE_UP) {
        move_rows(e, -visible_rows(e));
    } else if (key == KEY_PAGE_DOWN) {
        move_rows(e, visible_rows(e));
    }
    keep_caret_visible(e);
}

void editor_click(struct editor *e, int x, int y)
{
    int row = e->top_row + (y - e->y - PAD) / ROW;
    int column = (x - e->x - text_left(e) + cell_width() / 2) / cell_width();
    e->caret = advance_columns(e, index_of_row(e, row < 0 ? 0 : row), column < 0 ? 0 : column);
}

void editor_scroll(struct editor *e, int wheel)
{
    int last = row_of(e, e->length) - visible_rows(e) + 1;
    e->top_row += wheel * 3;
    e->top_row = e->top_row > last ? last : e->top_row;
    e->top_row = e->top_row < 0 ? 0 : e->top_row;
}

void editor_draw(struct editor *e, struct surface *s, bool focused)
{
    gfx_fill(s, e->x, e->y, e->width, e->height, 0xffffff);
    if (e->numbers)
        gfx_fill(s, e->x, e->y, GUTTER + 4, e->height, 0xf5f5f7);
    int cell = cell_width();
    int rows = visible_rows(e);
    int left = e->x + text_left(e);
    size_t index = index_of_row(e, e->top_row);
    int caret_row = row_of(e, e->caret);
    for (int row = 0; row < rows && index <= e->length; row++) {
        size_t end = line_end(e, index);
        int y = e->y + PAD + row * ROW;
        if (e->numbers) {
            char number[12];
            format(number, sizeof(number), "%d", e->top_row + row + 1);
            ui_text(s, e->x + GUTTER - 6 - ui_text_width(&face_small, number), y + 2, number, &face_small, 0xa1a1a6);
        }
        struct surface clip = ui_clip(s, left, y, e->x + e->width - PAD - left, ROW);
        int x = 0;
        for (size_t i = index; i < end && x < clip.width;) {
            char glyph[5] = { 0 };
            size_t bytes = next_character(e, i) - i;
            memcpy(glyph, e->text + i, bytes < 4 ? bytes : 4);
            const char *cursor = glyph;
            bytes = (size_t)ui_encode(ui_decode(&cursor), glyph);
            ui_text_n(&clip, x, 1, glyph, bytes, &face_mono, 0x1d1d1f);
            x += cell;
            i = next_character(e, i);
        }
        int caret_x = columns_between(e, index, e->caret) * cell;
        if (e->top_row + row == caret_row && focused && caret_x < clip.width)
            gfx_fill(s, left + caret_x, y + 1, 2, ROW - 2, 0x2f7cf6);
        if (end >= e->length)
            break;
        index = end + 1;
    }
}
