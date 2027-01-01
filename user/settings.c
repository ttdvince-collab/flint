#include "network.h"
#include "install.h"
#include "desktop.h"

#define SIDEBAR 170
#define PAD 24
#define PHOTO_SIZE 44
#define PHOTO_CHOICES 64
#define PHOTO_ROW 7
#define PHOTO_PAGE 6
#define WALLPAPER_ROWS 3
#define PICK_CHOICES 128
#define PICK_ROW 30
#define PICK_ROWS 13
#define CAT_PHOTO "pictures/flint-cat.png"
#define THUMB_WIDTH 176
#define THUMB_HEIGHT 99
#define FIELD_WIDTH 220

enum page { PAGE_GENERAL, PAGE_NETWORK, PAGE_STORE, PAGE_ACCOUNT, PAGE_USERS, PAGE_WALLPAPER, PAGE_TASKBAR, PAGE_INSTALL, PAGE_COUNT };
enum field_id { FIELD_NAME, FIELD_CURRENT, FIELD_NEW, FIELD_ADD_NAME, FIELD_ADD_PASSWORD, FIELD_COUNT };

static const char *const page_names[PAGE_COUNT] = { "General", "Network", "App Store", "Account", "Users", "Wallpaper",
                                                     "Taskbar", "Install" };

static enum page page;
static struct ui_field fields[FIELD_COUNT];
static int focus = -1;
static char message[96];
static bool message_good;
static char photo_paths[PHOTO_CHOICES][FLINT_NAME_MAX];
static int photo_count;
static int photo_first;
static int content_x(void)
{
    return SIDEBAR + PAD;
}

enum pick_target { PICK_NONE, PICK_WALLPAPER, PICK_PHOTO, PICK_LOGO };
static enum pick_target picking;
static char pick_paths[PICK_CHOICES][FLINT_NAME_MAX];
static int pick_count;
static int pick_scroll;
static int wallpaper_scroll;
static bool thumbnail_tried[WALLPAPER_CHOICES];
static struct wallpaper_choice wallpapers[WALLPAPER_CHOICES];
static uint32_t *thumbnails[WALLPAPER_CHOICES];
static int wallpaper_count;
static char update_status[96] = "Press Check to see the versions on GitHub.";
static bool override_pending;
static char store_status[96];
static uint64_t reset_armed;

static void say(bool good, const char *text)
{
    message_good = good;
    str_copy(message, text, sizeof(message));
}

static bool readable_picture(const char *name)
{
    struct flint_stat info;
    uint32_t me = geteuid();
    return image_file(name) && file_stat(name, &info) == 0 &&
           (me == FLINT_ROOT ||
            (info.owner == me ? (info.mode & FLINT_OWNER_READ) : (info.mode & FLINT_OTHER_READ)));
}

static void add_photo(const char *path)
{
    if (photo_count >= PHOTO_CHOICES || !readable_picture(path))
        return;
    for (int i = 0; i < photo_count; i++)
        if (!strcmp(photo_paths[i], path))
            return;
    str_copy(photo_paths[photo_count++], path, FLINT_NAME_MAX);
}

static void load_photo_choices(void)
{
    photo_count = 1;
    photo_first = 0;
    photo_paths[0][0] = 0;
    add_photo(CAT_PHOTO);
    char list[PICTURE_LIST_MAX];
    setting_load("photos", list, sizeof(list));
    char path[FLINT_NAME_MAX];
    for (int i = 0; picture_list_get(list, i, path, sizeof(path)); i++)
        add_photo(path);
    if (session_user()->photo[0])
        add_photo(session_user()->photo);
}

#define LOGO_CHOICES 12
#define LOGO_TILE 72
#define LOGO_STEP_X 96
#define LOGO_STEP_Y 108

static char logo_paths[LOGO_CHOICES][FLINT_NAME_MAX];
static int logo_count;

static void load_logos(void)
{
    logo_count = 0;
    str_copy(logo_paths[logo_count++], "cat", FLINT_NAME_MAX);
    str_copy(logo_paths[logo_count++], "vinbid", FLINT_NAME_MAX);
    char list[PICTURE_LIST_MAX];
    setting_load("logos", list, sizeof(list));
    char path[FLINT_NAME_MAX];
    for (int i = 0; logo_count < LOGO_CHOICES - 1 && picture_list_get(list, i, path, sizeof(path)); i++)
        str_copy(logo_paths[logo_count++], path, FLINT_NAME_MAX);
}

static void logo_position(int index, int *x, int *y)
{
    *x = content_x() + (index % 5) * LOGO_STEP_X;
    *y = 64 + (index / 5) * LOGO_STEP_Y;
}

static bool logo_selected(int index)
{
    const char *current = logo_current();
    return !strcmp(logo_paths[index], current) || (!current[0] && index == 0);
}

static const char *logo_name(int index)
{
    if (index == 0)
        return "Flint Cat";
    if (index == 1)
        return "vinbid";
    const char *base = logo_paths[index];
    for (const char *c = base; *c; c++)
        if (*c == '/')
            base = c + 1;
    return base;
}

static void open_picker(enum pick_target target)
{
    picking = target;
    pick_count = 0;
    pick_scroll = 0;
    char name[FLINT_NAME_MAX];
    for (int i = 0; pick_count < PICK_CHOICES && readdir(i, name, sizeof(name)) >= 0; i++)
        if (readable_picture(name))
            str_copy(pick_paths[pick_count++], name, FLINT_NAME_MAX);
}

static void load_wallpapers(void)
{
    for (int i = 0; i < WALLPAPER_CHOICES; i++) {
        free(thumbnails[i]);
        thumbnails[i] = 0;
        thumbnail_tried[i] = false;
    }
    wallpaper_scroll = 0;
    wallpaper_count = wallpaper_choices(wallpapers, WALLPAPER_CHOICES);
}

static void show_page(enum page next)
{
    page = next;
    focus = -1;
    picking = PICK_NONE;
    message[0] = 0;
    memset(fields, 0, sizeof(fields));
    fields[FIELD_CURRENT].secret = true;
    fields[FIELD_NEW].secret = true;
    fields[FIELD_ADD_PASSWORD].secret = true;
    if (page == PAGE_ACCOUNT) {
        str_copy(fields[FIELD_NAME].text, session_user()->name, UI_FIELD_MAX);
        load_photo_choices();
    } else if (page == PAGE_WALLPAPER) {
        load_wallpapers();
    } else if (page == PAGE_TASKBAR) {
        load_logos();
    } else if (page == PAGE_STORE && !store_count()) {
        str_copy(store_status, "Loading the App Store...", sizeof(store_status));
        desktop_present_now();
        store_refresh(store_status, sizeof(store_status));
    }
}

void settings_open(void)
{
    show_page(page);
}


static void draw_sidebar(int x, int y, int h)
{
    gfx_fill(&screen, x, y, SIDEBAR, h, 0xf2f2f5);
    gfx_fill(&screen, x + SIDEBAR - 1, y, 1, h, 0xdedee3);
    for (int i = 0; i < PAGE_COUNT; i++) {
        int row = y + 16 + i * 34;
        if (i == (int)page)
            ui_round_rect(&screen, x + 10, row, SIDEBAR - 20, 28, 7, 0x2f7cf6);
        ui_text(&screen, x + 22, row + 5, page_names[i], &face_ui, i == (int)page ? 0xffffff : 0x1d1d1f);
    }
}

static void label(int x, int y, const char *text)
{
    ui_text(&screen, x, y, text, &face_ui_bold, 0x1d1d1f);
}

static bool photo_paged(void)
{
    return photo_count + 1 > PHOTO_ROW;
}

static int photo_shown(void)
{
    int left = photo_count + 1 - photo_first;
    int room = photo_paged() ? PHOTO_PAGE : PHOTO_ROW;
    return left < room ? left : room;
}

static int photo_x(int index)
{
    return content_x() + index * (PHOTO_SIZE + 12);
}

static int photo_arrow_x(int side)
{
    return photo_x(PHOTO_PAGE) + side * 42;
}

static void photo_step(int direction)
{
    int next = photo_first + direction * PHOTO_PAGE;
    if (next >= 0 && next <= photo_count)
        photo_first = next;
}

static void draw_account(int x, int y)
{
    struct account *user = session_user();
    draw_avatar(&screen, x + content_x(), y + PAD, 72, user);
    ui_text(&screen, x + content_x() + 90, y + PAD + 14, user->name, &face_h2, 0x1d1d1f);
    ui_text(&screen, x + content_x() + 90, y + PAD + 44,
            accounts_persistent() ? "Saved on the FLINT disk" : "Kept until shutdown, no FLINT disk", &face_small,
            0x86868b);
    label(x + content_x(), y + 120, "Photo");
    ui_text(&screen, x + content_x() + 56, y + 122,
            "Click one to use it, or + to pick a picture.", &face_small, 0x86868b);
    for (int i = 0; i < photo_shown(); i++) {
        if (photo_first + i == photo_count) {
            ui_circle(&screen, x + photo_x(i), y + 148, PHOTO_SIZE, 0xe5e5ea);
            ui_text_center(&screen, x + photo_x(i), y + 154, PHOTO_SIZE, "+", &face_h2, 0x3a3a3c);
            continue;
        }
        const char *path = photo_paths[photo_first + i];
        struct account choice = *user;
        str_copy(choice.photo, path, sizeof(choice.photo));
        if (!strcmp(user->photo, path))
            ui_circle(&screen, x + photo_x(i) - 3, y + 145, PHOTO_SIZE + 6, 0x2f7cf6);
        draw_avatar(&screen, x + photo_x(i), y + 148, PHOTO_SIZE, &choice);
    }
    if (photo_paged()) {
        ui_button(&screen, x + photo_arrow_x(0), y + 155, 36, "\xe2\x80\xb9", false);
        ui_button(&screen, x + photo_arrow_x(1), y + 155, 36, "\xe2\x80\xba", false);
    }
    label(x + content_x(), y + 210, "Name");
    ui_field_draw(&screen, x + content_x(), y + 234, FIELD_WIDTH, &fields[FIELD_NAME], "Name", focus == FIELD_NAME);
    ui_button(&screen, x + content_x() + FIELD_WIDTH + 12, y + 234, 90, "Rename", false);
    label(x + content_x(), y + 284, "Password");
    ui_field_draw(&screen, x + content_x(), y + 308, FIELD_WIDTH, &fields[FIELD_CURRENT], "Current password",
                  focus == FIELD_CURRENT);
    ui_field_draw(&screen, x + content_x(), y + 348, FIELD_WIDTH, &fields[FIELD_NEW], "New password",
                  focus == FIELD_NEW);
    ui_button(&screen, x + content_x() + FIELD_WIDTH + 12, y + 348, 90, "Change", false);
}

static int user_row(int index)
{
    return 56 + index * 44;
}

static void draw_users(int x, int y, int w)
{
    int count;
    struct account *list = session_accounts(&count);
    label(x + content_x(), y + PAD, "Accounts on this computer");
    for (int i = 0; i < count; i++) {
        int row = y + user_row(i);
        draw_avatar(&screen, x + content_x(), row, 32, &list[i]);
        ui_text(&screen, x + content_x() + 44, row + 7, list[i].name, &face_ui, 0x1d1d1f);
        if (&list[i] == session_user())
            ui_text(&screen, x + w - PAD - 60, row + 7, "You", &face_small, 0x86868b);
        else
            ui_button(&screen, x + w - PAD - 90, row + 1, 90, "Remove", false);
    }
    int add_top = y + user_row(count) + 16;
    label(x + content_x(), add_top, "Add an account");
    ui_field_draw(&screen, x + content_x(), add_top + 24, FIELD_WIDTH, &fields[FIELD_ADD_NAME], "Name",
                  focus == FIELD_ADD_NAME);
    ui_field_draw(&screen, x + content_x(), add_top + 64, FIELD_WIDTH, &fields[FIELD_ADD_PASSWORD], "Password",
                  focus == FIELD_ADD_PASSWORD);
    ui_button(&screen, x + content_x() + FIELD_WIDTH + 12, add_top + 64, 90, "Add", true);
}

static void thumb_position(int index, int *tx, int *ty)
{
    *tx = content_x() + (index % 2) * (THUMB_WIDTH + 20);
    *ty = 56 + (index / 2 - wallpaper_scroll) * (THUMB_HEIGHT + 40);
}

static void draw_thumbnail(int x, int y, const uint32_t *pixels)
{
    for (int row = 0; row < THUMB_HEIGHT; row++) {
        int py = y + row;
        if (py < 0 || py >= screen.height)
            continue;
        for (int column = 0; column < THUMB_WIDTH; column++) {
            int px = x + column;
            int coverage = px >= 0 && px < screen.width ? ui_coverage(px, py, x, y, THUMB_WIDTH, THUMB_HEIGHT, 8) : 0;
            if (coverage) {
                uint32_t *pixel = screen.pixels + (size_t)py * screen.width + px;
                *pixel = ui_mix(*pixel, pixels[row * THUMB_WIDTH + column], coverage * 16);
            }
        }
    }
}

static int wallpaper_rows(void)
{
    return (wallpaper_count + 2) / 2;
}

static bool wallpaper_visible(int index)
{
    int row = index / 2 - wallpaper_scroll;
    return row >= 0 && row < WALLPAPER_ROWS;
}

static const uint32_t *thumbnail(int index)
{
    if (!thumbnail_tried[index]) {
        thumbnail_tried[index] = true;
        thumbnails[index] = malloc(THUMB_WIDTH * THUMB_HEIGHT * 4);
        if (thumbnails[index] &&
            !wallpaper_thumbnail(wallpapers[index].path, thumbnails[index], THUMB_WIDTH, THUMB_HEIGHT)) {
            free(thumbnails[index]);
            thumbnails[index] = 0;
        }
    }
    return thumbnails[index];
}

static void draw_wallpapers(int x, int y)
{
    label(x + content_x(), y + PAD, "Choose a wallpaper");
    ui_text(&screen, x + content_x() + 160, y + PAD + 2,
            wallpaper_rows() > WALLPAPER_ROWS ? "Scroll to see more. + adds a picture." : "Press + to add a picture.",
            &face_small, 0x86868b);
    for (int i = 0; i <= wallpaper_count; i++) {
        if (!wallpaper_visible(i))
            continue;
        if (i == wallpaper_count) {
            int px, py;
            thumb_position(i, &px, &py);
            ui_round_rect(&screen, x + px, y + py, THUMB_WIDTH, THUMB_HEIGHT, 8, 0xe5e5ea);
            ui_text_center(&screen, x + px, y + py + 30, THUMB_WIDTH, "+", &face_h1, 0x3a3a3c);
            ui_text_center(&screen, x + px, y + py + THUMB_HEIGHT + 8, THUMB_WIDTH, "Add a picture", &face_small,
                           0x3a3a3c);
            continue;
        }
        int tx, ty;
        thumb_position(i, &tx, &ty);
        if (!strcmp(wallpapers[i].path, wallpaper_current()))
            ui_round_rect(&screen, x + tx - 4, y + ty - 4, THUMB_WIDTH + 8, THUMB_HEIGHT + 8, 11, 0x2f7cf6);
        const uint32_t *pixels = thumbnail(i);
        if (pixels)
            draw_thumbnail(x + tx, y + ty, pixels);
        else
            ui_round_rect(&screen, x + tx, y + ty, THUMB_WIDTH, THUMB_HEIGHT, 8, 0xe5e5ea);
        ui_text_center(&screen, x + tx, y + ty + THUMB_HEIGHT + 8, THUMB_WIDTH, wallpapers[i].name, &face_small,
                       0x3a3a3c);
    }
}

static bool hit(int px, int py, int x, int y, int w, int h);

static const char *base_name(const char *path)
{
    const char *base = path;
    for (const char *c = path; *c; c++)
        if (*c == '/')
            base = c + 1;
    return base;
}

static void draw_picker(int x, int y, int w)
{
    int left = x + content_x();
    label(left, y + PAD, picking == PICK_PHOTO ? "Choose a photo" : picking == PICK_LOGO ? "Choose a logo" : "Choose a wallpaper");
    ui_button(&screen, x + w - PAD - 90, y + PAD - 6, 90, "Cancel", false);
    if (!pick_count)
        ui_text(&screen, left, y + 64, "No pictures yet. Save .jpg or .png files from the browser.", &face_small,
                0x86868b);
    for (int i = 0; i < PICK_ROWS && pick_scroll + i < pick_count; i++) {
        const char *path = pick_paths[pick_scroll + i];
        int row = y + 60 + i * PICK_ROW;
        if (i % 2 == 0)
            gfx_fill(&screen, left - 8, row, w - content_x() - PAD + 8, PICK_ROW, 0xf5f5f7);
        ui_text(&screen, left, row + 6, base_name(path), &face_ui, 0x1d1d1f);
        int width = ui_text_width(&face_ui, base_name(path));
        if (strcmp(base_name(path), path))
            ui_text(&screen, left + width + 10, row + 8, path, &face_small, 0x86868b);
    }
    if (pick_count > PICK_ROWS)
        ui_text(&screen, left, y + 60 + PICK_ROWS * PICK_ROW + 6, "Scroll to see more.", &face_small, 0x86868b);
}

static void pick(const char *path)
{
    enum pick_target target = picking;
    picking = PICK_NONE;
    if (target == PICK_PHOTO) {
        picture_list_add("photos", path);
        str_copy(session_user()->photo, path, FLINT_NAME_MAX);
        load_photo_choices();
        say(session_save(), "Photo saved");
    } else if (target == PICK_LOGO) {
        picture_list_add("logos", path);
        logo_set(path);
        load_logos();
        say(true, "Logo changed");
    } else {
        picture_list_add("wallpapers", path);
        wallpaper_apply(path);
        setting_save("wallpaper", path);
        load_wallpapers();
        say(true, "Wallpaper changed");
    }
}

static void click_picker(int x, int y, int w)
{
    if (hit(x, y, w - PAD - 90, PAD - 6, 90, UI_FIELD_HEIGHT)) {
        picking = PICK_NONE;
        return;
    }
    if (x < content_x() - 8 || y < 60)
        return;
    int row = (y - 60) / PICK_ROW;
    if (row < PICK_ROWS && pick_scroll + row < pick_count)
        pick(pick_paths[pick_scroll + row]);
}

static void draw_taskbar_page(int x, int y)
{
    label(x + content_x(), y + PAD, "Start button logo");
    ui_text(&screen, x + content_x() + 160, y + PAD + 2, "Press + to use your own picture.", &face_small, 0x86868b);
    for (int i = 0; i <= logo_count && i < LOGO_CHOICES; i++) {
        int tx, ty;
        logo_position(i, &tx, &ty);
        tx += x;
        ty += y;
        if (i < logo_count && logo_selected(i))
            ui_round_rect(&screen, tx - 4, ty - 4, LOGO_TILE + 8, LOGO_TILE + 8, 15, 0x2f7cf6);
        ui_round_rect(&screen, tx, ty, LOGO_TILE, LOGO_TILE, 12, i < logo_count ? 0x2a2a32 : 0xe5e5ea);
        if (i == logo_count) {
            ui_text_center(&screen, tx, ty + 14, LOGO_TILE, "+", &face_h1, 0x3a3a3c);
            ui_text_center(&screen, tx - 12, ty + LOGO_TILE + 8, LOGO_TILE + 24, "Add a picture", &face_small,
                           0x3a3a3c);
            continue;
        }
        draw_logo(&screen, tx + 18, ty + 18, 36, logo_paths[i]);
        char name[FLINT_NAME_MAX];
        str_copy(name, logo_name(i), sizeof(name));
        name[ui_fit(&face_small, name, LOGO_TILE + 20)] = 0;
        ui_text_center(&screen, tx - 10, ty + LOGO_TILE + 8, LOGO_TILE + 20, name, &face_small, 0x3a3a3c);
    }
}

static void click_taskbar_page(int x, int y)
{
    for (int i = 0; i <= logo_count && i < LOGO_CHOICES; i++) {
        int tx, ty;
        logo_position(i, &tx, &ty);
        if (!hit(x, y, tx, ty, LOGO_TILE, LOGO_TILE))
            continue;
        if (i == logo_count) {
            open_picker(PICK_LOGO);
        } else {
            logo_set(logo_paths[i]);
            say(true, "Logo changed");
        }
        return;
    }
}

static int general_row(int index)
{
    static const int rows[] = { 64, 178, 338, 430 };
    return rows[index];
}

static void draw_update(int left, int top)
{
    label(left, top, "Software Update");
    ui_text(&screen, left, top + 24, update_status, &face_small, 0x3a3a3c);
    char choice[64];
    update_choice_text(choice, sizeof(choice));
    ui_button(&screen, left, top + 46, 36, "\xe2\x80\xb9", false);
    ui_text(&screen, left + 48, top + 52, choice, &face_ui, 0x1d1d1f);
    ui_button(&screen, left + 250, top + 46, 36, "\xe2\x80\xba", false);
    ui_button(&screen, left + 298, top + 46, 90, "Check", false);
    const char *action = update_ready() ? "Restart Now" : override_pending ? "Install Anyway" : "Install";
    ui_button(&screen, left, top + 90, 140, action, true);
    char installed[32];
    if (update_installed(installed, sizeof(installed)))
        ui_button(&screen, left + 152, top + 90, 236, "Use the Boot Disk Version", false);
}

static void draw_general(int x, int y, int w)
{
    int left = x + content_x();
    ui_text(&screen, left, y + PAD, "flint " FLINT_VERSION, &face_h2, 0x1d1d1f);
    ui_text(&screen, left + ui_text_width(&face_h2, "flint " FLINT_VERSION) + 12, y + PAD + 8, "by vinbid",
            &face_small, 0x86868b);
    int top = y + general_row(0);
    label(left, top, "Time Zone");
    char zone[64];
    timezone_text(zone, sizeof(zone));
    ui_button(&screen, left, top + 24, 36, "\xe2\x80\xb9", false);
    ui_text(&screen, left + 48, top + 30, zone, &face_ui, 0x1d1d1f);
    ui_button(&screen, left + 250, top + 24, 36, "\xe2\x80\xba", false);
    ui_button(&screen, left + 298, top + 24, 90, "Detect", false);
    ui_button(&screen, left, top + 62, 190, clock_24_hour() ? "24-Hour Time: On" : "24-Hour Time: Off", false);
    ui_button(&screen, left + 202, top + 62, 186, effects_enabled() ? "Disable Bloat" : "Enable Bloat", false);
    draw_update(left, y + general_row(1));
    top = y + general_row(2);
    label(left, top, "Factory Reset");
    ui_text(&screen, left, top + 24, "Erases every account, setting and file on the FLINT disk, then restarts.",
            &face_small, 0x3a3a3c);
    bool armed = reset_armed && uptime_ms() - reset_armed < 5000;
    ui_round_rect(&screen, left, top + 46, 190, UI_FIELD_HEIGHT, 8, armed ? 0x991b1b : 0xdc2626);
    ui_text_center(&screen, left, top + 52, 190, armed ? "Click Again to Erase" : "Erase Everything",
                   &face_ui_bold, 0xffffff);
    top = y + general_row(3);
    label(left, top, "Safe Mode");
    ui_text(&screen, left + 90, top + 2, "Starts once without the network, Wi-Fi and sound.",
            &face_small, 0x3a3a3c);
    ui_button(&screen, left, top + 24, 190, "Restart in Safe Mode", false);
    (void)w;
}

static void install_selected(void)
{
    if (update_ready()) {
        power(POWER_REBOOT);
        return;
    }
    int result = update_install(update_status, sizeof(update_status), override_pending);
    override_pending = result < 0;
}

static void click_update(int x, int y)
{
    int top = general_row(1);
    if (hit(x, y, content_x(), top + 46, 36, UI_FIELD_HEIGHT)) {
        update_step(-1);
        override_pending = false;
    } else if (hit(x, y, content_x() + 250, top + 46, 36, UI_FIELD_HEIGHT)) {
        update_step(1);
        override_pending = false;
    } else if (hit(x, y, content_x() + 298, top + 46, 90, UI_FIELD_HEIGHT)) {
        str_copy(update_status, "Checking GitHub...", sizeof(update_status));
        desktop_present_now();
        update_refresh(update_status, sizeof(update_status));
        override_pending = false;
    } else if (hit(x, y, content_x(), top + 90, 140, UI_FIELD_HEIGHT)) {
        install_selected();
    } else if (hit(x, y, content_x() + 152, top + 90, 236, UI_FIELD_HEIGHT)) {
        char installed[32];
        if (update_installed(installed, sizeof(installed)))
            update_remove(update_status, sizeof(update_status));
    }
}

static void click_general(int x, int y)
{
    int top = general_row(0) + 24;
    if (hit(x, y, content_x(), top, 36, UI_FIELD_HEIGHT))
        timezone_step(-1);
    else if (hit(x, y, content_x() + 250, top, 36, UI_FIELD_HEIGHT))
        timezone_step(1);
    else if (hit(x, y, content_x() + 298, top, 90, UI_FIELD_HEIGHT))
        say(timezone_detect(), "Time zone detected");
    else if (hit(x, y, content_x(), general_row(0) + 62, 190, UI_FIELD_HEIGHT))
        clock_set_24_hour(!clock_24_hour());
    else if (hit(x, y, content_x() + 202, general_row(0) + 62, 186, UI_FIELD_HEIGHT)) {
        effects_set(!effects_enabled());
        say(true, effects_enabled() ? "Wobbly windows and cursor blur are on" : "Wobbly windows and cursor blur are off");
    }
    click_update(x, y);
    if (hit(x, y, content_x(), general_row(3) + 24, 190, UI_FIELD_HEIGHT) && !power_safe_mode())
        say(false, "Safe mode needs flint installed or a FLINT disk");
    if (hit(x, y, content_x(), general_row(2) + 46, 190, UI_FIELD_HEIGHT)) {
        if (reset_armed && uptime_ms() - reset_armed < 5000)
            factory_reset();
        else
            reset_armed = uptime_ms();
    }
}

static int store_row(int index)
{
    return 64 + index * 64;
}

static void draw_store(int x, int y, int w)
{
    int left = x + content_x();
    ui_text(&screen, left, y + PAD, "App Store", &face_h2, 0x1d1d1f);
    ui_button(&screen, x + w - PAD - 90, y + PAD - 2, 90, "Refresh", false);
    ui_text(&screen, left, y + PAD + 30, store_status, &face_small, 0x86868b);
    for (int i = 0; i < store_count(); i++) {
        int top = y + store_row(i) + 20;
        ui_round_rect(&screen, left - 8, top - 6, w - content_x() - PAD + 16, 54, 10, 0xf5f5f7);
        ui_text(&screen, left, top, store_title(i), &face_ui_bold, 0x1d1d1f);
        ui_text(&screen, left, top + 22, store_about(i), &face_small, 0x6e6e73);
        if (store_installed(i)) {
            ui_button(&screen, x + w - PAD - 178, top + 6, 84, "Open", true);
            ui_button(&screen, x + w - PAD - 86, top + 6, 86, "Remove", false);
        } else {
            ui_button(&screen, x + w - PAD - 86, top + 6, 86, "Install", true);
        }
    }
}

static void click_store(int x, int y, int w)
{
    if (hit(x, y, w - PAD - 90, PAD - 2, 90, UI_FIELD_HEIGHT)) {
        str_copy(store_status, "Loading the App Store...", sizeof(store_status));
        desktop_present_now();
        store_refresh(store_status, sizeof(store_status));
        return;
    }
    for (int i = 0; i < store_count(); i++) {
        int top = store_row(i) + 20 + 6;
        if (store_installed(i)) {
            if (hit(x, y, w - PAD - 178, top, 84, UI_FIELD_HEIGHT))
                store_open(i);
            else if (hit(x, y, w - PAD - 86, top, 86, UI_FIELD_HEIGHT))
                store_remove(i, store_status, sizeof(store_status));
        } else if (hit(x, y, w - PAD - 86, top, 86, UI_FIELD_HEIGHT)) {
            store_install(i, store_status, sizeof(store_status));
        }
    }
}

void settings_draw(int x, int y, int w, int h)
{
    gfx_fill(&screen, x, y, w, h, 0xffffff);
    draw_sidebar(x, y, h);
    if (!session_user())
        return;
    if (picking)
        draw_picker(x, y, w);
    else if (page == PAGE_GENERAL)
        draw_general(x, y, w);
    else if (page == PAGE_NETWORK)
        network_panel_draw(&screen, x + content_x(), y + PAD, w - content_x() - PAD, SETTINGS_HEIGHT - PAD * 2, false);
    else if (page == PAGE_STORE)
        draw_store(x, y, w);
    else if (page == PAGE_ACCOUNT)
        draw_account(x, y);
    else if (page == PAGE_USERS)
        draw_users(x, y, w);
    else if (page == PAGE_TASKBAR)
        draw_taskbar_page(x, y);
    else if (page == PAGE_INSTALL)
        install_panel_draw(&screen, x + content_x(), y + PAD, w - content_x() - PAD, false);
    else
        draw_wallpapers(x, y);
    if (message[0])
        ui_text(&screen, x + content_x(), y + h - 32, message, &face_ui_bold, message_good ? 0x16a34a : 0xdc2626);
}

static bool hit(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void rename_user(void)
{
    struct account *user = session_user();
    char *name = fields[FIELD_NAME].text;
    int count;
    struct account *list = session_accounts(&count);
    if (!name[0]) {
        say(false, "Type a name");
        return;
    }
    for (int i = 0; i < count; i++) {
        if (&list[i] != user && !strcmp(list[i].name, name)) {
            say(false, "That name is already used");
            return;
        }
    }
    for (char *c = name; *c; c++)
        if (*c == '\t')
            *c = ' ';
    str_copy(user->name, name, sizeof(user->name));
    say(session_save(), "Name saved");
}

static void change_password(void)
{
    struct account *user = session_user();
    if (!account_check(user, fields[FIELD_CURRENT].text)) {
        say(false, "The current password is wrong");
        return;
    }
    if (!fields[FIELD_NEW].text[0]) {
        say(false, "Type a new password");
        return;
    }
    account_set_password(user, fields[FIELD_NEW].text);
    memset(fields[FIELD_CURRENT].text, 0, UI_FIELD_MAX);
    memset(fields[FIELD_NEW].text, 0, UI_FIELD_MAX);
    say(session_save(), "Password changed");
}

static void add_user(void)
{
    char error[96];
    if (session_add(fields[FIELD_ADD_NAME].text, fields[FIELD_ADD_PASSWORD].text, error, sizeof(error)) &&
        !error[0]) {
        memset(fields[FIELD_ADD_NAME].text, 0, UI_FIELD_MAX);
        memset(fields[FIELD_ADD_PASSWORD].text, 0, UI_FIELD_MAX);
        say(true, "Account added");
    } else {
        say(false, error);
    }
}

static void click_account(int x, int y)
{
    for (int i = 0; i < photo_shown(); i++) {
        if (hit(x, y, photo_x(i), 148, PHOTO_SIZE, PHOTO_SIZE) && photo_first + i == photo_count) {
            open_picker(PICK_PHOTO);
            return;
        }
        if (hit(x, y, photo_x(i), 148, PHOTO_SIZE, PHOTO_SIZE)) {
            str_copy(session_user()->photo, photo_paths[photo_first + i], FLINT_NAME_MAX);
            say(session_save(), "Photo saved");
        }
    }
    if (photo_paged() && hit(x, y, photo_arrow_x(0), 155, 36, UI_FIELD_HEIGHT))
        photo_step(-1);
    else if (photo_paged() && hit(x, y, photo_arrow_x(1), 155, 36, UI_FIELD_HEIGHT))
        photo_step(1);
    if (hit(x, y, content_x(), 234, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_NAME;
    else if (hit(x, y, content_x(), 308, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_CURRENT;
    else if (hit(x, y, content_x(), 348, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_NEW;
    else if (hit(x, y, content_x() + FIELD_WIDTH + 12, 234, 90, UI_FIELD_HEIGHT))
        rename_user();
    else if (hit(x, y, content_x() + FIELD_WIDTH + 12, 348, 90, UI_FIELD_HEIGHT))
        change_password();
}

static void click_users(int x, int y, int w)
{
    int count;
    struct account *list = session_accounts(&count);
    for (int i = 0; i < count; i++) {
        if (&list[i] != session_user() && hit(x, y, w - PAD - 90, user_row(i) + 1, 90, UI_FIELD_HEIGHT)) {
            session_remove(i);
            say(true, "Account removed");
            return;
        }
    }
    int add_top = user_row(count) + 16;
    if (hit(x, y, content_x(), add_top + 24, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_ADD_NAME;
    else if (hit(x, y, content_x(), add_top + 64, FIELD_WIDTH, UI_FIELD_HEIGHT))
        focus = FIELD_ADD_PASSWORD;
    else if (hit(x, y, content_x() + FIELD_WIDTH + 12, add_top + 64, 90, UI_FIELD_HEIGHT))
        add_user();
}

static void click_wallpapers(int x, int y)
{
    for (int i = 0; i <= wallpaper_count; i++) {
        if (!wallpaper_visible(i))
            continue;
        int tx, ty;
        thumb_position(i, &tx, &ty);
        if (i == wallpaper_count) {
            if (hit(x, y, tx, ty, THUMB_WIDTH, THUMB_HEIGHT))
                open_picker(PICK_WALLPAPER);
            continue;
        }
        if (hit(x, y, tx, ty, THUMB_WIDTH, THUMB_HEIGHT)) {
            wallpaper_apply(wallpapers[i].path);
            setting_save("wallpaper", wallpapers[i].path);
            say(true, "Wallpaper changed");
        }
    }
}

void settings_click(int x, int y)
{
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (hit(x, y, 10, 16 + i * 34, SIDEBAR - 20, 28)) {
            show_page((enum page)i);
            return;
        }
    }
    focus = -1;
    if (picking)
        click_picker(x, y, SETTINGS_WIDTH);
    else if (page == PAGE_GENERAL)
        click_general(x, y);
    else if (page == PAGE_NETWORK)
        network_panel_click(x - content_x(), y - PAD, SETTINGS_WIDTH - content_x() - PAD);
    else if (page == PAGE_STORE)
        click_store(x, y, SETTINGS_WIDTH);
    else if (page == PAGE_ACCOUNT)
        click_account(x, y);
    else if (page == PAGE_USERS)
        click_users(x, y, SETTINGS_WIDTH);
    else if (page == PAGE_TASKBAR)
        click_taskbar_page(x, y);
    else if (page == PAGE_INSTALL) {
        if (install_panel_click(x - content_x(), y - PAD, SETTINGS_WIDTH - content_x() - PAD) &&
            install_panel_pending()) {
            desktop_present_now();
            install_panel_run();
        }
    } else
        click_wallpapers(x, y);
}

void settings_scroll(int wheel)
{
    if (picking) {
        int last = pick_count - PICK_ROWS;
        pick_scroll += wheel > 0 ? 3 : -3;
        pick_scroll = pick_scroll > last ? last : pick_scroll;
        pick_scroll = pick_scroll < 0 ? 0 : pick_scroll;
    } else if (page == PAGE_WALLPAPER) {
        int last = wallpaper_rows() - WALLPAPER_ROWS;
        wallpaper_scroll += wheel > 0 ? 1 : -1;
        wallpaper_scroll = wallpaper_scroll > last ? last : wallpaper_scroll;
        wallpaper_scroll = wallpaper_scroll < 0 ? 0 : wallpaper_scroll;
    } else if (page == PAGE_ACCOUNT && photo_paged()) {
        photo_step(wheel > 0 ? 1 : -1);
    } else if (page == PAGE_NETWORK) {
        network_panel_scroll(wheel > 0 ? 2 : -2);
    }
}

bool settings_tick(void)
{
    return page == PAGE_NETWORK && !picking && network_panel_tick();
}

bool settings_key(int key)
{
    if (picking) {
        if (key == 27)
            picking = PICK_NONE;
        return true;
    }
    if (page == PAGE_NETWORK)
        return network_panel_key(key);
    if (page == PAGE_INSTALL) {
        bool used = install_panel_key(key);
        if (install_panel_pending()) {
            desktop_present_now();
            install_panel_run();
        }
        return used;
    }
    if (focus < 0)
        return false;
    if (key == '\n') {
        if (focus == FIELD_NAME)
            rename_user();
        else if (focus == FIELD_CURRENT)
            focus = FIELD_NEW;
        else if (focus == FIELD_NEW)
            change_password();
        else if (focus == FIELD_ADD_NAME)
            focus = FIELD_ADD_PASSWORD;
        else
            add_user();
    } else if (key == '\t') {
        int first = page == PAGE_ACCOUNT ? FIELD_NAME : FIELD_ADD_NAME;
        int last = page == PAGE_ACCOUNT ? FIELD_NEW : FIELD_ADD_PASSWORD;
        focus = focus >= last ? first : focus + 1;
    } else if (key == 27) {
        focus = -1;
    } else {
        ui_field_key(&fields[focus], key);
    }
    return true;
}
