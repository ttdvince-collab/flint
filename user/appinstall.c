#include "fli.h"
#include "image.h"
#include "ui.h"

#define WIDTH 440
#define DOUBLE_CLICK_MS 500
#define HEIGHT 330
#define PAD 24
#define ICON 72
#define BUTTON_W 110
#define BUTTON_Y (HEIGHT - PAD - UI_FIELD_HEIGHT)
#define CANCEL_X (WIDTH - PAD - BUTTON_W * 2 - 10)
#define ACCEPT_X (WIDTH - PAD - BUTTON_W)

enum screen_state { ASKING, INSTALLED, FAILED };

static struct surface canvas;
static int window_id;
static enum screen_state state;
static struct fli_package package;
static struct picture icon;
static bool icon_ok;
static const char *problem;
static char app_path[FLINT_NAME_MAX];
static uint8_t *old_app;
static size_t old_size;
static bool replacing;
static struct fli_info old_info;
static bool old_known;
static bool on_disk;

static uint8_t *read_file(const char *path, size_t *size)
{
    struct flint_stat info;
    if (file_stat(path, &info) < 0 || !info.size || info.size > FLI_MAX_SIZE + FLI_INFO_MAX)
        return 0;
    int fd = open(path, 0);
    if (fd < 0)
        return 0;
    uint8_t *data = malloc(info.size);
    size_t length = 0;
    long count;
    while (data && length < info.size && (count = read(fd, data + length, info.size - length)) > 0)
        length += (size_t)count;
    close(fd);
    if (data && length != info.size) {
        free(data);
        return 0;
    }
    *size = length;
    return data;
}

static void text(int x, int y, const char *value, const struct typeface *face, uint32_t color)
{
    struct surface clip = ui_clip(&canvas, x, y, WIDTH - PAD - x, 40);
    ui_text(&clip, 0, 0, value, face, color);
}

static void wrapped(int x, int y, int width, const char *value, uint32_t color)
{
    while (*value) {
        size_t length = ui_fit(&face_ui, value, width);
        if (value[length]) {
            size_t space = length;
            while (space && value[space] != ' ')
                space--;
            length = space ? space : length;
        }
        if (!length)
            return;
        ui_text_n(&canvas, x, y, value, length, &face_ui, color);
        value += length;
        while (*value == ' ')
            value++;
        y += 20;
    }
}

static void draw_icon(void)
{
    if (icon_ok) {
        picture_draw(&canvas, PAD, PAD, ICON, ICON, &icon, 0, false);
        return;
    }
    char letter[5] = { 0 };
    const char *end = package.info.title;
    ui_decode(&end);
    size_t length = (size_t)(end - package.info.title);
    memcpy(letter, package.info.title, length < sizeof(letter) ? length : sizeof(letter) - 1);
    ui_round_rect(&canvas, PAD, PAD, ICON, ICON, 16, 0x2f7cf6);
    ui_text_center(&canvas, PAD, PAD + (ICON - face_h1.ascent - face_h1.descent) / 2, ICON, letter, &face_h1, 0xffffff);
}

static void draw(void)
{
    gfx_fill(&canvas, 0, 0, WIDTH, HEIGHT, 0xffffff);
    if (state == FAILED) {
        ui_text(&canvas, PAD, PAD, "Could not install", &face_h2, 0x1d1d1f);
        wrapped(PAD, PAD + 44, WIDTH - PAD * 2, problem, 0x6e6e73);
        ui_button(&canvas, ACCEPT_X, BUTTON_Y, BUTTON_W, "Close", true);
        win_present(window_id, canvas.pixels);
        return;
    }
    char line[96];
    int left = PAD + ICON + 18;
    draw_icon();
    text(left, PAD + 2, package.info.title, &face_h2, 0x1d1d1f);
    format(line, sizeof(line), "Version %s, %lu KB", package.info.version,
           (unsigned long)((package.program_size + 1023) / 1024));
    text(left, PAD + 34, line, &face_ui, 0x6e6e73);
    format(line, sizeof(line), "Says it is by %s", package.info.author);
    text(left, PAD + 54, line, &face_ui, 0x6e6e73);
    int y = PAD + ICON + 22;
    wrapped(PAD, y, WIDTH - PAD * 2, package.info.about, 0x1d1d1f);
    y += 50;
    if (state == INSTALLED) {
        wrapped(PAD, y, WIDTH - PAD * 2,
                on_disk ? "Installed. Find it in Files, under Applications."
                        : "Installed until shutdown, because there is no FLINT disk.", 0x16803c);
        ui_button(&canvas, CANCEL_X, BUTTON_Y, BUTTON_W, "Done", false);
        ui_button(&canvas, ACCEPT_X, BUTTON_Y, BUTTON_W, "Open", true);
    } else {
        if (replacing) {
            if (old_known)
                format(line, sizeof(line), "Replaces version %s by %s.", old_info.version, old_info.author);
            else
                str_copy(line, "Replaces the copy you already have.", sizeof(line));
            text(PAD, y, line, &face_ui, 0x1d1d1f);
        }
        if (package.script)
            wrapped(PAD, y + 26, WIDTH - PAD * 2,
                    "This app can only use its own window and save file. It cannot open your files or go online.",
                    0x6e6e73);
        else
            wrapped(PAD, y + 26, WIDTH - PAD * 2,
                    "This app can open your files and use the internet. Only install it if you trust where it came from.",
                    0xb45309);
        ui_button(&canvas, CANCEL_X, BUTTON_Y, BUTTON_W, "Cancel", false);
        ui_button(&canvas, ACCEPT_X, BUTTON_Y, BUTTON_W, replacing ? "Replace" : "Install", true);
    }
    win_present(window_id, canvas.pixels);
}

static bool save(const uint8_t *data, size_t size, const uint8_t *footer, size_t footer_size)
{
    int fd = open(app_path, FLINT_O_CREATE);
    if (fd < 0)
        return false;
    bool ok = write(fd, data, size) == (long)size &&
              (!footer_size || write(fd, footer, footer_size) == (long)footer_size);
    return close(fd) == 0 && ok;
}

static void install(void)
{
    uint8_t footer[FLI_INFO_MAX];
    size_t footer_size = fli_footer_write(&package.info, footer, sizeof(footer));
    if (footer_size && save(package.program, package.program_size, footer, footer_size)) {
        state = INSTALLED;
        return;
    }
    if (replacing)
        save(old_app, old_size, 0, 0);
    else
        unlink(app_path);
    state = FAILED;
    problem = replacing ? "The app could not be saved. The disk may be full. Your old version was kept."
                        : "The app could not be saved. The disk may be full.";
}

static void load_package(const char *path)
{
    size_t size = 0;
    uint8_t *data = read_file(path, &size);
    state = FAILED;
    if (!data) {
        problem = "This file could not be opened, or it is larger than 8 MB.";
        return;
    }
    if (!fli_parse(data, size, &package, &problem))
        return;
    icon_ok = package.icon && picture_decode(&icon, (const char *)package.icon, package.icon_size, ICON * 2);
    struct flint_sysinfo system;
    sysinfo(&system);
    on_disk = system.disk_mounted;
    format(app_path, sizeof(app_path), "%s%s.app", on_disk ? "disk/" : "", package.info.name);
    struct flint_stat existing;
    replacing = file_stat(app_path, &existing) == 0;
    if (replacing) {
        old_app = read_file(app_path, &old_size);
        if (!old_app) {
            problem = "Another account already has an app with this name.";
            return;
        }
        old_known = fli_footer_read(old_app, old_size, &old_info);
    }
    state = ASKING;
}

static void quit(void)
{
    win_destroy(window_id);
    exit(0);
}

static void accept(void)
{
    if (state == ASKING) {
        install();
        return;
    }
    if (state == INSTALLED)
        open_file(app_path);
    quit();
}

static bool hit(int x, int y, int left)
{
    return x >= left && x < left + BUTTON_W && y >= BUTTON_Y && y < BUTTON_Y + UI_FIELD_HEIGHT;
}

int main(int argc, char **argv)
{
    char path[FLINT_NAME_MAX] = "";
    size_t used = 0;
    for (int i = 1; i < argc && used < sizeof(path); i++)
        used += (size_t)format(path + used, sizeof(path) - used, i > 1 ? " %s" : "%s", argv[i]);
    load_package(path);
    canvas = (struct surface){ malloc(WIDTH * HEIGHT * 4), WIDTH, HEIGHT, WIDTH };
    window_id = win_create("Install app", WIDTH, HEIGHT);
    if (!canvas.pixels || window_id < 0) {
        puts("appinstall: cannot open a window");
        return 1;
    }
    draw();
    int buttons = 0;
    uint64_t opened = uptime_ms();
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            if (event.type == EVENT_CLOSE || (event.type == EVENT_KEY && event.key == 27))
                quit();
            if (event.type != EVENT_MOUSE)
                continue;
            bool pressed = (event.buttons & MOUSE_LEFT) && !(buttons & MOUSE_LEFT);
            buttons = event.buttons;
            /* the second half of a double click on the file must not press Install */
            if (uptime_ms() - opened < DOUBLE_CLICK_MS)
                continue;
            if (pressed && hit(event.x, event.y, ACCEPT_X))
                accept();
            else if (pressed && state != FAILED && hit(event.x, event.y, CANCEL_X))
                quit();
            changed |= pressed;
        }
        if (changed)
            draw();
        sleep_ms(15);
    }
}
