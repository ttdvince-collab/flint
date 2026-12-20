#include "ui.h"

#define TOOLBAR 46
#define PAD 14
#define ROW 19
#define MAX_TEXT (1024 * 1024)
#define SAVE_WIDTH 92

static struct surface canvas;
static int window_id;
static char *text;
static size_t length;
static size_t capacity;
static size_t caret;
static int top_row;
static struct ui_field path;
static bool path_focused;
static bool edited;
static char status[64];
static int buttons_down;

static int cell_width(void)
{
    return (ui_advance(&face_mono, 'M') + 32) >> 6;
}

static int visible_rows(void)
{
    return (canvas.height - TOOLBAR - PAD * 2) / ROW;
}

static bool reserve(size_t needed)
{
    if (needed <= capacity)
        return true;
    size_t grown = capacity ? capacity * 2 : 4096;
    while (grown < needed)
        grown *= 2;
    char *bigger = realloc(text, grown);
    if (!bigger)
        return false;
    text = bigger;
    capacity = grown;
    return true;
}

static void load(const char *name)
{
    int fd = open(name, 0);
    if (fd < 0) {
        str_copy(status, "New file", sizeof(status));
        return;
    }
    char chunk[4096];
    long count;
    while ((count = read(fd, chunk, sizeof(chunk))) > 0 && length + (size_t)count < MAX_TEXT) {
        if (!reserve(length + (size_t)count + 1))
            break;
        memcpy(text + length, chunk, (size_t)count);
        length += (size_t)count;
    }
    close(fd);
    str_copy(status, "Opened", sizeof(status));
}

static void save(void)
{
    if (!path.text[0]) {
        str_copy(status, "Type a file name first", sizeof(status));
        path_focused = true;
        return;
    }
    int fd = open(path.text, FLINT_O_CREATE);
    if (fd < 0) {
        str_copy(status, "Could not save", sizeof(status));
        return;
    }
    bool ok = write(fd, text, length) == (long)length;
    close(fd);
    edited = !ok;
    str_copy(status, ok ? "Saved" : "Could not save", sizeof(status));
}

static size_t line_start(size_t index)
{
    while (index && text[index - 1] != '\n')
        index--;
    return index;
}

static size_t line_end(size_t index)
{
    while (index < length && text[index] != '\n')
        index++;
    return index;
}

static int row_of(size_t index)
{
    int row = 0;
    for (size_t i = 0; i < index; i++)
        row += text[i] == '\n';
    return row;
}

static size_t index_of_row(int row)
{
    size_t index = 0;
    while (row > 0 && index < length) {
        if (text[index++] == '\n')
            row--;
    }
    return index;
}

static int columns_between(size_t from, size_t to)
{
    int columns = 0;
    for (size_t i = from; i < to; i++)
        columns += ((unsigned char)text[i] & 0xc0) != 0x80;
    return columns;
}

static size_t advance_columns(size_t from, int columns)
{
    size_t end = line_end(from);
    size_t index = from;
    while (index < end && columns > 0) {
        index++;
        while (index < end && ((unsigned char)text[index] & 0xc0) == 0x80)
            index++;
        columns--;
    }
    return index;
}

static void keep_caret_visible(void)
{
    int row = row_of(caret);
    if (row < top_row)
        top_row = row;
    if (row >= top_row + visible_rows())
        top_row = row - visible_rows() + 1;
}

static void insert(const char *bytes, size_t count)
{
    if (length + count >= MAX_TEXT || !reserve(length + count + 1))
        return;
    memmove(text + caret + count, text + caret, length - caret);
    memcpy(text + caret, bytes, count);
    length += count;
    caret += count;
    edited = true;
    status[0] = 0;
}

static size_t previous_character(size_t index)
{
    if (!index)
        return 0;
    index--;
    while (index && ((unsigned char)text[index] & 0xc0) == 0x80)
        index--;
    return index;
}

static size_t next_character(size_t index)
{
    if (index >= length)
        return length;
    index++;
    while (index < length && ((unsigned char)text[index] & 0xc0) == 0x80)
        index++;
    return index;
}

static void erase(size_t from, size_t to)
{
    if (to <= from)
        return;
    memmove(text + from, text + to, length - to);
    length -= to - from;
    caret = from;
    edited = true;
    status[0] = 0;
}

static void move_rows(int rows)
{
    size_t start = line_start(caret);
    int column = columns_between(start, caret);
    int row = row_of(caret) + rows;
    row = row < 0 ? 0 : row;
    caret = advance_columns(index_of_row(row), column);
}

static void text_key(int key)
{
    if (key >= ' ' && key < 127) {
        char c = (char)key;
        insert(&c, 1);
    } else if (key == '\n') {
        insert("\n", 1);
    } else if (key == '\t') {
        insert("    ", 4);
    } else if (key == '\b') {
        erase(previous_character(caret), caret);
    } else if (key == KEY_DELETE) {
        erase(caret, next_character(caret));
    } else if (key == KEY_LEFT) {
        caret = previous_character(caret);
    } else if (key == KEY_RIGHT) {
        caret = next_character(caret);
    } else if (key == KEY_UP) {
        move_rows(-1);
    } else if (key == KEY_DOWN) {
        move_rows(1);
    } else if (key == KEY_HOME) {
        caret = line_start(caret);
    } else if (key == KEY_END) {
        caret = line_end(caret);
    } else if (key == KEY_PAGE_UP) {
        move_rows(-visible_rows());
    } else if (key == KEY_PAGE_DOWN) {
        move_rows(visible_rows());
    }
    keep_caret_visible();
}

static void handle_key(int key)
{
    if (!path_focused) {
        text_key(key);
        return;
    }
    if (key == '\n' || key == 27)
        path_focused = false;
    else
        ui_field_key(&path, key);
}

static int save_x(void)
{
    return canvas.width - SAVE_WIDTH - 12;
}

static void draw_toolbar(void)
{
    gfx_fill(&canvas, 0, 0, canvas.width, TOOLBAR, 0xe4e4e7);
    gfx_fill(&canvas, 0, TOOLBAR - 1, canvas.width, 1, 0xd2d2d6);
    int field_width = save_x() - 24 - 150;
    ui_field_draw(&canvas, 12, 8, field_width, &path, "File name, e.g. disk/notes.txt", path_focused);
    const char *label = status[0] ? status : edited ? "Edited" : "";
    ui_text(&canvas, 24 + field_width, 14, label, &face_small, 0x6e6e73);
    ui_round_rect(&canvas, save_x(), 8, SAVE_WIDTH, UI_FIELD_HEIGHT, 8, 0x2f7cf6);
    ui_icon(&canvas, save_x() + 10, 12, &icon_save, 0);
    ui_text(&canvas, save_x() + 38, 14, "Save", &face_ui_bold, 0xffffff);
}

static void draw_text(void)
{
    gfx_fill(&canvas, 0, TOOLBAR, canvas.width, canvas.height - TOOLBAR, 0xffffff);
    int cell = cell_width();
    int rows = visible_rows();
    size_t index = index_of_row(top_row);
    int caret_row = row_of(caret);
    for (int row = 0; row < rows && index <= length; row++) {
        size_t end = line_end(index);
        int y = TOOLBAR + PAD + row * ROW;
        struct surface clip = ui_clip(&canvas, PAD, y, canvas.width - PAD * 2, ROW);
        int x = 0;
        for (size_t i = index; i < end;) {
            const char *cursor = text + i;
            uint32_t code = ui_decode(&cursor);
            char glyph[4];
            int bytes = ui_encode(code, glyph);
            ui_text_n(&clip, x, 1, glyph, (size_t)bytes, &face_mono, 0x1d1d1f);
            x += cell;
            i = (size_t)(cursor - text);
        }
        if (top_row + row == caret_row && !path_focused)
            gfx_fill(&canvas, PAD + columns_between(index, caret) * cell, y + 1, 2, ROW - 2, 0x2f7cf6);
        if (end >= length)
            break;
        index = end + 1;
    }
}

static void present(void)
{
    draw_text();
    draw_toolbar();
    win_present(window_id, canvas.pixels);
}

static void click(int x, int y)
{
    if (y < TOOLBAR) {
        if (x >= save_x() && x < save_x() + SAVE_WIDTH)
            save();
        else
            path_focused = x < save_x() - 150;
        return;
    }
    path_focused = false;
    int row = top_row + (y - TOOLBAR - PAD) / ROW;
    int column = (x - PAD + cell_width() / 2) / cell_width();
    caret = advance_columns(index_of_row(row < 0 ? 0 : row), column < 0 ? 0 : column);
}

static void handle_event(const struct flint_event *event)
{
    if (event->type == EVENT_CLOSE) {
        win_destroy(window_id);
        exit(0);
    }
    if (event->type == EVENT_KEY) {
        handle_key(event->key);
        return;
    }
    if (event->wheel) {
        top_row += event->wheel * 3;
        int last = row_of(length) - visible_rows() + 1;
        top_row = top_row > last ? last : top_row;
        top_row = top_row < 0 ? 0 : top_row;
    }
    bool pressed = (event->buttons & MOUSE_LEFT) && !(buttons_down & MOUSE_LEFT);
    buttons_down = event->buttons;
    if (pressed)
        click(event->x, event->y);
}

int main(int argc, char **argv)
{
    struct flint_fb_info screen;
    fb_info(&screen);
    int width = (int)screen.width - 200 < 760 ? (int)screen.width - 200 : 760;
    int height = (int)screen.height - 220 < 540 ? (int)screen.height - 220 : 540;
    canvas = (struct surface){ malloc((size_t)width * height * 4), width, height, width };
    window_id = win_create("notes", width, height);
    if (!canvas.pixels || window_id < 0 || !reserve(4096)) {
        puts("edit: cannot open a window");
        return 1;
    }
    size_t used = 0;
    for (int i = 1; i < argc && used < UI_FIELD_MAX; i++)
        used += (size_t)format(path.text + used, UI_FIELD_MAX - used, i > 1 ? " %s" : "%s", argv[i]);
    if (path.text[0])
        load(path.text);
    else
        path_focused = true;
    present();
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            handle_event(&event);
            changed = true;
        }
        if (changed)
            present();
        sleep_ms(15);
    }
}
