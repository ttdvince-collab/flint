#include "editor.h"
#include "fli.h"

#define TOOLBAR 88
#define STATUS 30
#define PAD 12
#define LIST_ROW 34
#define PROJECTS_MAX 64

enum view { VIEW_CODE, VIEW_OPEN, VIEW_HELP };
enum focus { FOCUS_TITLE, FOCUS_AUTHOR, FOCUS_VERSION, FOCUS_ABOUT, FOCUS_CODE };
enum tool { TOOL_RUN, TOOL_SAVE, TOOL_INSTALL, TOOL_OPEN, TOOL_HELP, TOOL_COUNT };

struct example {
    const char *title;
    const char *about;
    const char *code;
};

static const struct example examples[] = {
    { "Counter", "Counts your clicks and remembers them.",
      "// Change anything you like, then press Run.\n"
      "size(360, 180)\n"
      "\n"
      "let count = load(\"count\", 0)\n"
      "\n"
      "function draw() {\n"
      "    clear(\"white\")\n"
      "    text(\"Clicks: \" + count, 24, 24, 28, \"blue\")\n"
      "    button(\"Click me\", 24, 90, 140, add)\n"
      "    button(\"Reset\", 176, 90, 100, reset)\n"
      "}\n"
      "\n"
      "function add() {\n"
      "    count = count + 1\n"
      "    save(\"count\", count)\n"
      "}\n"
      "\n"
      "function reset() {\n"
      "    count = 0\n"
      "    save(\"count\", count)\n"
      "}\n" },
    { "Paint", "Draw with the mouse.",
      "// Hold the mouse button and move to draw.\n"
      "size(520, 400)\n"
      "\n"
      "let color = \"black\"\n"
      "let dots = []\n"
      "\n"
      "function draw() {\n"
      "    clear(\"white\")\n"
      "    for (const dot of dots) circle(dot.x, dot.y, 5, dot.color)\n"
      "    rect(0, 0, width, 50, \"lightgray\")\n"
      "    button(\"Black\", 10, 10, 80, () => color = \"black\")\n"
      "    button(\"Red\", 100, 10, 80, () => color = \"red\")\n"
      "    button(\"Blue\", 190, 10, 80, () => color = \"blue\")\n"
      "    button(\"Clear\", 430, 10, 80, () => dots = [])\n"
      "}\n"
      "\n"
      "function click(x, y) {\n"
      "    dots.push({ x: x, y: y, color: color })\n"
      "}\n"
      "\n"
      "function drag(x, y) {\n"
      "    click(x, y)\n"
      "}\n" },
    { "Apple Catch", "Move with the arrow keys and catch the apples.",
      "// A small game. tick() runs about 30 times a second.\n"
      "size(400, 420)\n"
      "\n"
      "let basket = 160\n"
      "let apple = { x: 200, y: 0 }\n"
      "let speed = 4\n"
      "let score = 0\n"
      "let best = load(\"best\", 0)\n"
      "let over = false\n"
      "\n"
      "function draw() {\n"
      "    clear(\"skyblue\")\n"
      "    rect(0, 390, width, 30, \"green\")\n"
      "    rect(basket, 370, 80, 20, \"brown\")\n"
      "    circle(apple.x, apple.y, 12, \"red\")\n"
      "    text(\"Score \" + score + \"   Best \" + best, 12, 12, 17)\n"
      "    if (over) {\n"
      "        text(\"Game over\", 120, 150, 28)\n"
      "        button(\"Play again\", 135, 200, 130, again)\n"
      "    }\n"
      "}\n"
      "\n"
      "function tick() {\n"
      "    if (over) return\n"
      "    apple.y = apple.y + speed\n"
      "    if (apple.y < 365) return\n"
      "    if (apple.x > basket - 10 && apple.x < basket + 90) {\n"
      "        score = score + 1\n"
      "        speed = speed + 0.3\n"
      "        apple = { x: random(20, 380), y: 0 }\n"
      "    } else {\n"
      "        over = true\n"
      "        if (score > best) {\n"
      "            best = score\n"
      "            save(\"best\", best)\n"
      "        }\n"
      "    }\n"
      "}\n"
      "\n"
      "function key(name) {\n"
      "    if (name == \"ArrowLeft\") basket = Math.max(0, basket - 25)\n"
      "    if (name == \"ArrowRight\") basket = Math.min(320, basket + 25)\n"
      "}\n"
      "\n"
      "function again() {\n"
      "    apple = { x: random(20, 380), y: 0 }\n"
      "    speed = 4\n"
      "    score = 0\n"
      "    over = false\n"
      "}\n" },
};
#define EXAMPLE_COUNT ((int)(sizeof(examples) / sizeof(examples[0])))

static const char *const help[][2] = {
    { "size(width, height)", "How big the window is. Put it on the first line." },
    { "function draw()", "Draws your app. flint runs it again after every click, key and tick." },
    { "function click(x, y)", "Runs when the mouse is pressed. drag(x, y) runs while it moves." },
    { "function key(name)", "Runs for a key: \"a\", \"Enter\", \"ArrowLeft\"..." },
    { "function tick()", "Runs about 30 times a second, for games and animations." },
    { "clear(color)", "Fills the window with one color." },
    { "text(words, x, y, size, color)", "Writes words. Size and color can be left out." },
    { "rect(x, y, width, height, color)", "Draws a box." },
    { "circle(x, y, radius, color)", "Draws a circle. x and y are its middle." },
    { "button(label, x, y, width, action)", "A button that runs the function you give it." },
    { "save(name, value), load(name, other)", "Keeps something after the app closes." },
    { "random(low, high)", "Picks a whole number. width and height are the window size." },
    { "Colors", "\"red\", \"blue\", \"skyblue\"... or any color like \"#2f7cf6\"." },
};
#define HELP_COUNT ((int)(sizeof(help) / sizeof(help[0])))

static struct surface canvas;
static int window_id;
static struct editor editor;
static enum view view;
static enum focus focus = FOCUS_CODE;
static struct ui_field fields[4];
static bool details_edited;
static char status[120];
static bool status_bad;
static char project_path[FLINT_NAME_MAX];
static char replace_path[FLINT_NAME_MAX];
static uint8_t *icon;
static size_t icon_size;
static char projects[PROJECTS_MAX][FLINT_NAME_MAX];
static int project_count;
static int list_scroll;
static int buttons_down = MOUSE_LEFT;

static const char *const tool_labels[] = { "Run", "Save", "Install", "Open", "Help" };
static const int field_limits[] = { 31, 31, 15, 79 };

static void say(bool bad, const char *text)
{
    status_bad = bad;
    str_copy(status, text, sizeof(status));
}

static bool edited(void)
{
    return editor.edited || details_edited;
}

static void tool_place(int tool, int *x, int *y, int *w)
{
    static const int widths[] = { 64, 64, 76, 72, 72 };
    bool top = tool < TOOL_OPEN;
    *y = top ? 10 : 48;
    *w = widths[tool];
    *x = canvas.width - PAD - *w;
    for (int i = tool + 1; i < (top ? TOOL_OPEN : TOOL_COUNT); i++)
        *x -= widths[i] + 8;
}

static void field_place(int field, int *x, int *y, int *w)
{
    int room = canvas.width - PAD * 2 - 220 - 12;
    int version = 64;
    int author = (room - version - 16) * 2 / 5;
    int title = room - version - 16 - author;
    *y = field == FOCUS_ABOUT ? 48 : 10;
    *x = field == FOCUS_AUTHOR ? PAD + title + 8 : field == FOCUS_VERSION ? PAD + title + author + 16 : PAD;
    *w = field == FOCUS_TITLE ? title : field == FOCUS_AUTHOR ? author : field == FOCUS_VERSION ? version : room;
}

static const char *disk(void)
{
    struct flint_sysinfo info;
    sysinfo(&info);
    return info.disk_mounted ? "disk/" : "";
}

static void copy_trimmed(const char *from, char *out, size_t size)
{
    while (*from == ' ')
        from++;
    str_copy(out, from, size);
    for (size_t length = strlen(out); length && out[length - 1] == ' ';)
        out[--length] = 0;
}

static void file_name(const char *title, char *out, size_t size)
{
    size_t used = 0;
    for (const char *c = title; *c && used + 1 < size; c++) {
        char letter = *c >= 'A' && *c <= 'Z' ? (char)(*c + 32) : *c;
        if ((letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9'))
            out[used++] = letter;
        else if (used && out[used - 1] != '-')
            out[used++] = '-';
    }
    while (used && out[used - 1] == '-')
        used--;
    out[used] = 0;
    if (!used)
        str_copy(out, "app", size);
}

static bool collect(struct fli_info *info)
{
    memset(info, 0, sizeof(*info));
    copy_trimmed(fields[FOCUS_TITLE].text, info->title, sizeof(info->title));
    copy_trimmed(fields[FOCUS_AUTHOR].text, info->author, sizeof(info->author));
    copy_trimmed(fields[FOCUS_VERSION].text, info->version, sizeof(info->version));
    copy_trimmed(fields[FOCUS_ABOUT].text, info->about, sizeof(info->about));
    file_name(info->title, info->name, sizeof(info->name));
    return info->title[0] && info->author[0] && info->version[0];
}

static bool write_file(const char *path, const void *data, size_t size, const void *more, size_t more_size)
{
    int fd = open(path, FLINT_O_CREATE);
    if (fd < 0)
        return false;
    bool ok = write(fd, data, size) == (long)size && (!more_size || write(fd, more, more_size) == (long)more_size);
    return close(fd) == 0 && ok;
}

static bool write_package(const char *path, const struct fli_info *info)
{
    size_t room = editor.length + icon_size + FLI_OVERHEAD;
    uint8_t *out = malloc(room);
    size_t size = out ? fli_build(info, editor.text, editor.length, icon, icon_size, out, room) : 0;
    bool ok = size && write_file(path, out, size, 0, 0);
    free(out);
    return ok;
}

static void fill_missing(struct fli_info *info)
{
    if (!info->title[0])
        str_copy(info->title, "Untitled", sizeof(info->title));
    if (!info->author[0])
        str_copy(info->author, "unknown", sizeof(info->author));
    if (!info->version[0])
        str_copy(info->version, "1.0", sizeof(info->version));
}

/* Unsaved work is kept in its own file, so closing or opening something else never loses it. */
static bool keep_backup(void)
{
    if (!edited() || !editor.length)
        return false;
    struct fli_info info;
    collect(&info);
    fill_missing(&info);
    char path[FLINT_NAME_MAX];
    format(path, sizeof(path), "%sunsaved-app-%u.fli", disk(), geteuid());
    return write_package(path, &info);
}

static bool save(void)
{
    struct fli_info info;
    if (!collect(&info)) {
        focus = !info.title[0] ? FOCUS_TITLE : !info.author[0] ? FOCUS_AUTHOR : FOCUS_VERSION;
        say(true, !info.title[0]    ? "Give your app a name first."
                  : !info.author[0] ? "Type your name first, so people know who made it."
                                    : "Type a version first, like 1.0.");
        return false;
    }
    if (!editor.length) {
        say(true, "There is no code to save yet.");
        return false;
    }
    char path[FLINT_NAME_MAX];
    char line[120];
    struct flint_stat existing;
    format(path, sizeof(path), "%s%s.fli", disk(), info.name);
    if (strcmp(path, project_path) && strcmp(path, replace_path) && file_stat(path, &existing) == 0) {
        str_copy(replace_path, path, sizeof(replace_path));
        format(line, sizeof(line), "%s already exists. Press the button again to replace it.", path);
        say(true, line);
        return false;
    }
    if (!write_package(path, &info)) {
        say(true, "Could not save. The disk may be full, or the file belongs to someone else.");
        return false;
    }
    str_copy(project_path, path, sizeof(project_path));
    replace_path[0] = 0;
    editor.edited = false;
    details_edited = false;
    format(line, sizeof(line), disk()[0] ? "Saved as %s" : "Saved as %s until shutdown (no FLINT disk)", path);
    say(false, line);
    return true;
}

static void run(void)
{
    struct fli_info info;
    uint8_t footer[FLI_INFO_MAX];
    char path[FLINT_NAME_MAX];
    char args[FLINT_NAME_MAX + 16];
    if (!editor.length) {
        say(true, "There is no code to run yet.");
        return;
    }
    collect(&info);
    fill_missing(&info);
    size_t footer_size = fli_footer_write(&info, footer, sizeof(footer));
    format(path, sizeof(path), "appmaker-%u.run", geteuid());
    format(args, sizeof(args), "runapp %s", path);
    if (!write_file(path, editor.text, editor.length, footer, footer_size) || spawn("bin/runapp", args) < 0)
        say(true, "Could not start your app.");
    else
        say(false, "Running. Close its window when you are done.");
}

static void use_details(const struct fli_info *info)
{
    str_copy(fields[FOCUS_TITLE].text, info->title, UI_FIELD_MAX);
    str_copy(fields[FOCUS_AUTHOR].text, info->author, UI_FIELD_MAX);
    str_copy(fields[FOCUS_VERSION].text, info->version, UI_FIELD_MAX);
    str_copy(fields[FOCUS_ABOUT].text, info->about, UI_FIELD_MAX);
    details_edited = false;
    replace_path[0] = 0;
    view = VIEW_CODE;
    focus = FOCUS_CODE;
}

static void use_example(const struct example *example)
{
    struct fli_info info = { .version = "1.0" };
    str_copy(info.title, example->title, sizeof(info.title));
    str_copy(info.about, example->about, sizeof(info.about));
    str_copy(info.author, fields[FOCUS_AUTHOR].text, sizeof(info.author));
    free(icon);
    icon = 0;
    icon_size = 0;
    project_path[0] = 0;
    editor_set(&editor, example->code, strlen(example->code));
    use_details(&info);
}

static bool open_project(const char *path)
{
    struct flint_stat info;
    struct fli_package package;
    const char *error = "This file could not be opened.";
    int fd = file_stat(path, &info) == 0 && info.size <= FLI_MAX_SIZE ? open(path, 0) : -1;
    if (fd < 0) {
        say(true, error);
        return false;
    }
    uint8_t *data = malloc(info.size + 1);
    size_t length = 0;
    long count;
    while (data && length < info.size && (count = read(fd, data + length, info.size - length)) > 0)
        length += (size_t)count;
    close(fd);
    bool ok = data && fli_parse(data, length, &package, &error);
    if (ok && !package.script) {
        error = "This app was not written in JavaScript, so App Maker cannot change it.";
        ok = false;
    }
    if (ok && !editor_set(&editor, (const char *)package.program, package.program_size)) {
        error = "This app is too large for App Maker.";
        ok = false;
    }
    if (ok) {
        free(icon);
        icon = package.icon_size ? malloc(package.icon_size) : 0;
        icon_size = icon ? package.icon_size : 0;
        if (icon)
            memcpy(icon, package.icon, icon_size);
        str_copy(project_path, path, sizeof(project_path));
        use_details(&package.info);
    } else {
        say(true, error);
    }
    free(data);
    return ok;
}

static void list_projects(void)
{
    char name[FLINT_NAME_MAX];
    project_count = 0;
    list_scroll = 0;
    for (int i = 0; project_count < PROJECTS_MAX && readdir(i, name, sizeof(name)) >= 0; i++)
        if (package_file(name))
            str_copy(projects[project_count++], name, FLINT_NAME_MAX);
}

static int code_bottom(void)
{
    return canvas.height - STATUS;
}

static int list_y(int index)
{
    return TOOLBAR + 44 + index * LIST_ROW + (index >= EXAMPLE_COUNT ? 44 : 0) - list_scroll;
}

static void draw_list(void)
{
    gfx_fill(&canvas, 0, TOOLBAR, canvas.width, code_bottom() - TOOLBAR, 0xffffff);
    struct surface area = ui_clip(&canvas, 0, TOOLBAR, canvas.width, code_bottom() - TOOLBAR);
    ui_text(&area, PAD + 8, list_y(0) - TOOLBAR - 30, "Start from an example", &face_ui_bold, 0x1d1d1f);
    ui_text(&area, PAD + 8, list_y(EXAMPLE_COUNT) - TOOLBAR - 30, "Your .fli files", &face_ui_bold, 0x1d1d1f);
    if (!project_count)
        ui_text(&area, PAD + 8, list_y(EXAMPLE_COUNT) - TOOLBAR, "None yet. Press Save to make one.", &face_ui,
                0x86868b);
    for (int i = 0; i < EXAMPLE_COUNT + project_count; i++) {
        int y = list_y(i) - TOOLBAR;
        if (y <= -LIST_ROW || y >= area.height)
            continue;
        ui_round_rect(&area, PAD, y, canvas.width - PAD * 2, LIST_ROW - 4, 7, 0xf5f5f7);
        bool example = i < EXAMPLE_COUNT;
        int end = ui_text(&area, PAD + 12, y + 6, example ? examples[i].title : projects[i - EXAMPLE_COUNT], &face_ui,
                          0x1d1d1f);
        if (example)
            ui_text(&area, end + 14, y + 8, examples[i].about, &face_small, 0x86868b);
    }
}

static void draw_help(void)
{
    gfx_fill(&canvas, 0, TOOLBAR, canvas.width, code_bottom() - TOOLBAR, 0xffffff);
    struct surface area = ui_clip(&canvas, 0, TOOLBAR, canvas.width, code_bottom() - TOOLBAR);
    ui_text(&area, PAD + 8, 12 - list_scroll, "Apps are written in JavaScript. These are the flint commands:",
            &face_ui_bold, 0x1d1d1f);
    for (int i = 0; i < HELP_COUNT; i++) {
        int y = 44 + i * 27 - list_scroll;
        ui_text(&area, PAD + 8, y, help[i][0], &face_mono, 0x2563eb);
        ui_text(&area, PAD + 306, y, help[i][1], &face_small, 0x1d1d1f);
    }
}

static void draw(void)
{
    static const char *const hints[] = { "App name", "Your name", "1.0", "What does it do?" };
    int x, y, w;
    gfx_fill(&canvas, 0, 0, canvas.width, TOOLBAR, 0xe4e4e7);
    gfx_fill(&canvas, 0, TOOLBAR - 1, canvas.width, 1, 0xd2d2d6);
    for (int i = 0; i < 4; i++) {
        field_place(i, &x, &y, &w);
        ui_field_draw(&canvas, x, y, w, &fields[i], hints[i], (int)focus == i);
    }
    for (int i = 0; i < TOOL_COUNT; i++) {
        tool_place(i, &x, &y, &w);
        bool back = (i == TOOL_OPEN && view == VIEW_OPEN) || (i == TOOL_HELP && view == VIEW_HELP);
        ui_button(&canvas, x, y, w, back ? "Back" : tool_labels[i], i == TOOL_RUN);
    }
    if (view == VIEW_OPEN)
        draw_list();
    else if (view == VIEW_HELP)
        draw_help();
    else
        editor_draw(&editor, &canvas, focus == FOCUS_CODE);
    gfx_fill(&canvas, 0, code_bottom(), canvas.width, STATUS, 0xf0f0f2);
    gfx_fill(&canvas, 0, code_bottom(), canvas.width, 1, 0xd2d2d6);
    const char *line = status[0] ? status : edited() ? "Not saved yet" : "";
    ui_text(&canvas, PAD, code_bottom() + 7, line, &face_small, status_bad && status[0] ? 0xdc2626 : 0x6e6e73);
    win_present(window_id, canvas.pixels);
}

static void use_tool(int tool)
{
    status[0] = 0;
    if (tool == TOOL_RUN) {
        run();
    } else if (tool == TOOL_SAVE) {
        save();
    } else if (tool == TOOL_INSTALL) {
        if ((!edited() && project_path[0]) || save())
            open_file(project_path);
    } else if (tool == TOOL_OPEN) {
        view = view == VIEW_OPEN ? VIEW_CODE : VIEW_OPEN;
        list_projects();
    } else {
        view = view == VIEW_HELP ? VIEW_CODE : VIEW_HELP;
        list_scroll = 0;
    }
}

static void click_list(int y)
{
    for (int i = 0; i < EXAMPLE_COUNT + project_count; i++) {
        int top = list_y(i);
        if (y < top || y >= top + LIST_ROW - 4)
            continue;
        bool kept = keep_backup();
        if (!kept && edited() && editor.length) {
            say(true, "Could not keep your unsaved app, so nothing was opened. Press Save first.");
            return;
        }
        bool opened = true;
        if (i < EXAMPLE_COUNT)
            use_example(&examples[i]);
        else
            opened = open_project(projects[i - EXAMPLE_COUNT]);
        if (opened)
            say(false, kept ? "Opened. Your unsaved app was kept, look for unsaved-app in Open." : "Opened. Press Run to try it.");
        return;
    }
}

static void click(int px, int py)
{
    int x, y, w;
    for (int i = 0; i < TOOL_COUNT; i++) {
        tool_place(i, &x, &y, &w);
        if (px >= x && px < x + w && py >= y && py < y + UI_FIELD_HEIGHT) {
            use_tool(i);
            return;
        }
    }
    for (int i = 0; i < 4; i++) {
        field_place(i, &x, &y, &w);
        if (px >= x && px < x + w && py >= y && py < y + UI_FIELD_HEIGHT)
            focus = (enum focus)i;
    }
    if (py < TOOLBAR || py >= code_bottom())
        return;
    if (view == VIEW_OPEN) {
        click_list(py);
    } else if (view == VIEW_CODE) {
        focus = FOCUS_CODE;
        editor_click(&editor, px, py);
    }
}

static void scroll(int wheel)
{
    if (view == VIEW_CODE) {
        editor_scroll(&editor, wheel);
        return;
    }
    int rows = view == VIEW_OPEN ? list_y(EXAMPLE_COUNT + project_count) + list_scroll - TOOLBAR : 44 + HELP_COUNT * 27;
    int last = rows + 12 - (code_bottom() - TOOLBAR);
    list_scroll += wheel * 40;
    list_scroll = list_scroll > last ? last : list_scroll;
    list_scroll = list_scroll < 0 ? 0 : list_scroll;
}

static void type(int key)
{
    if (focus != FOCUS_CODE) {
        struct ui_field *field = &fields[focus];
        if (key == '\t' || key == '\n') {
            focus = (enum focus)(focus + 1);
        } else if (key == '\b' || (int)strlen(field->text) < field_limits[focus]) {
            if (ui_field_key(field, key))
                details_edited = true;
            status[0] = 0;
        }
        return;
    }
    if (view != VIEW_CODE) {
        if (key == 27)
            view = VIEW_CODE;
        return;
    }
    size_t before = editor.length;
    editor_key(&editor, key);
    if (editor.length != before)
        status[0] = 0;
}

static void handle(const struct flint_event *event)
{
    if (event->type == EVENT_CLOSE) {
        keep_backup();
        win_destroy(window_id);
        exit(0);
    }
    if (event->type == EVENT_KEY)
        type(event->key);
    if (event->type != EVENT_MOUSE)
        return;
    if (event->wheel)
        scroll(event->wheel);
    bool pressed = (event->buttons & MOUSE_LEFT) && !(buttons_down & MOUSE_LEFT);
    buttons_down = event->buttons;
    if (pressed)
        click(event->x, event->y);
}

int main(int argc, char **argv)
{
    struct flint_fb_info screen;
    fb_info(&screen);
    int width = (int)screen.width - 60 < 860 ? (int)screen.width - 60 : 860;
    int height = (int)screen.height - 130 < 600 ? (int)screen.height - 130 : 600;
    canvas = (struct surface){ malloc((size_t)width * height * 4), width, height, width };
    window_id = win_create("App Maker", width, height);
    if (!canvas.pixels || window_id < 0) {
        puts("appmaker: cannot open a window");
        return 1;
    }
    editor = (struct editor){ .y = TOOLBAR, .width = width, .height = code_bottom() - TOOLBAR, .numbers = true,
                              .indent = true };
    use_example(&examples[0]);
    say(false, "This is an example. Press Run to try it, or Help to see the commands.");
    char path[FLINT_NAME_MAX] = "";
    size_t used = 0;
    for (int i = 1; i < argc && used < sizeof(path); i++)
        used += (size_t)format(path + used, sizeof(path) - used, i > 1 ? " %s" : "%s", argv[i]);
    if (path[0] && open_project(path))
        say(false, "Opened. Press Run to try it.");
    draw();
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            handle(&event);
            changed = true;
        }
        if (changed)
            draw();
        sleep_ms(15);
    }
}
