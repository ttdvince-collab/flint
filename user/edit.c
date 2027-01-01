#include "editor.h"

#define TOOLBAR 46
#define SAVE_WIDTH 92

static struct surface canvas;
static int window_id;
static struct editor editor;
static struct ui_field path;
static bool path_focused;
static char status[64];
static int buttons_down;

static void load(const char *name)
{
    int fd = open(name, 0);
    if (fd < 0) {
        str_copy(status, "New file", sizeof(status));
        return;
    }
    struct flint_stat info = { 0 };
    file_stat(name, &info);
    char *data = malloc(info.size + 1);
    size_t length = 0;
    long count;
    while (data && length < info.size && (count = read(fd, data + length, info.size - length)) > 0)
        length += (size_t)count;
    close(fd);
    bool ok = data && editor_set(&editor, data, length);
    free(data);
    str_copy(status, ok ? "Opened" : "Too large to open", sizeof(status));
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
    bool ok = write(fd, editor.text, editor.length) == (long)editor.length;
    ok = close(fd) == 0 && ok;
    editor.edited = !ok;
    str_copy(status, ok ? "Saved" : "Could not save", sizeof(status));
}

static void handle_key(int key)
{
    if (!path_focused) {
        size_t before = editor.length;
        editor_key(&editor, key);
        if (editor.length != before)
            status[0] = 0;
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
    const char *label = status[0] ? status : editor.edited ? "Edited" : "";
    ui_text(&canvas, 24 + field_width, 14, label, &face_small, 0x6e6e73);
    ui_round_rect(&canvas, save_x(), 8, SAVE_WIDTH, UI_FIELD_HEIGHT, 8, 0x2f7cf6);
    ui_icon(&canvas, save_x() + 10, 12, &icon_save, 0);
    ui_text(&canvas, save_x() + 38, 14, "Save", &face_ui_bold, 0xffffff);
}

static void present(void)
{
    editor_draw(&editor, &canvas, !path_focused);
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
    editor_click(&editor, x, y);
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
    if (event->wheel)
        editor_scroll(&editor, event->wheel);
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
    if (!canvas.pixels || window_id < 0 || !editor_set(&editor, "", 0)) {
        puts("edit: cannot open a window");
        return 1;
    }
    editor.y = TOOLBAR;
    editor.width = width;
    editor.height = height - TOOLBAR;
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
