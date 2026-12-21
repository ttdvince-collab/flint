#include "flint.h"
#include "install.h"

#define ROW 28
#define LIST_TOP 92

static struct flint_disk disks[INSTALL_DISKS_MAX];
static int disk_count;
static int chosen = -1;
static struct ui_field confirm = { "", false };
static bool confirm_focus;
static char note[112];
static int phase;
static bool done;
static uint64_t last_refresh;
static bool online;

static bool hit(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void refresh(void)
{
    if (last_refresh && uptime_ms() - last_refresh < 1000)
        return;
    last_refresh = uptime_ms();
    struct flint_wifi_info wifi;
    online = wifi_info(&wifi) >= 0 && wifi.state == WIFI_CONNECTED;
    int count = install_disks(disks, INSTALL_DISKS_MAX);
    disk_count = count > 0 ? count : 0;
    if (chosen >= disk_count)
        chosen = -1;
}

static int bottom_top(void)
{
    return LIST_TOP + INSTALL_DISKS_MAX / 2 * ROW + 8;
}

int install_panel_height(void)
{
    return bottom_top() + UI_FIELD_HEIGHT + 40;
}

static void size_text(char *out, size_t size, uint64_t bytes)
{
    uint64_t gb = bytes / 1000000000ull;
    if (gb)
        format(out, size, "%u GB", (unsigned)gb);
    else
        format(out, size, "%u MB", (unsigned)(bytes / 1000000ull));
}

static void run_now(void)
{
    struct flint_install request;
    memset(&request, 0, sizeof(request));
    request.disk = chosen;
    str_copy(request.confirm, confirm.text, sizeof(request.confirm));
    int result = install_run(&request);
    str_copy(note, request.message[0] ? request.message : "The install did not finish", sizeof(note));
    done = result == 0;
    confirm.text[0] = 0;
    last_refresh = 0;
}

void install_panel_draw(struct surface *s, int x, int y, int width, bool dark)
{
    refresh();
    uint32_t text = dark ? 0xffffff : 0x1d1d1f;
    uint32_t quiet = dark ? 0xd1d5db : 0x6e6e73;
    uint32_t warn = dark ? 0xfca5a5 : 0xdc2626;
    ui_text(s, x, y, "Install flint", &face_ui_bold, text);
    ui_text(s, x, y + 22, "Erase a disk and make flint the only system.", &face_small, quiet);
    ui_text(s, x, y + 38, "Everything on that disk, like Windows or Linux, is deleted.", &face_small, warn);
    if (!online && !done) {
        ui_text(s, x, y + 64, "Connect to Wi-Fi first to unlock this.", &face_small, quiet);
        return;
    }
    ui_text(s, x, y + 64, "Pick the disk to erase:", &face_small, quiet);
    char line[64];
    for (int i = 0; i < disk_count && i < INSTALL_DISKS_MAX / 2; i++) {
        int row = y + LIST_TOP + i * ROW;
        if (i == chosen)
            ui_round_rect(s, x - 6, row, width + 12, ROW - 2, 6, 0xdc2626);
        uint32_t color = i == chosen ? 0xffffff : text;
        ui_text(s, x + 4, row + 5, disks[i].name, &face_ui, color);
        size_text(line, sizeof(line), disks[i].bytes);
        if (disks[i].booted)
            str_copy(line + strlen(line), ", has your flint files", sizeof(line) - strlen(line));
        ui_text(s, x + width - ui_text_width(&face_small, line) - 4, row + 7, line, &face_small, color);
    }
    int bottom = y + bottom_top();
    ui_field_draw(s, x, bottom, width - 150, &confirm, "Type ERASE", confirm_focus);
    ui_round_rect(s, x + width - 140, bottom, 140, UI_FIELD_HEIGHT, 8, 0xdc2626);
    ui_text_center(s, x + width - 140, bottom + 6, 140, "Erase and install", &face_ui_bold, 0xffffff);
    if (note[0])
        ui_text(s, x, bottom + 40, note, &face_small, done ? (dark ? 0x86efac : 0x16a34a) : warn);
}

static void start_install(void)
{
    if (chosen < 0) {
        str_copy(note, "Pick a disk first", sizeof(note));
        return;
    }
    if (strcmp(confirm.text, "ERASE")) {
        str_copy(note, "Type ERASE in capitals to confirm", sizeof(note));
        return;
    }
    str_copy(note, "Installing, keep the computer on...", sizeof(note));
    phase = 1;
}

bool install_panel_click(int x, int y, int width)
{
    confirm_focus = false;
    if (!online || phase)
        return false;
    for (int i = 0; i < disk_count && i < INSTALL_DISKS_MAX / 2; i++) {
        if (hit(x, y, -6, LIST_TOP + i * ROW, width + 12, ROW - 2)) {
            chosen = i;
            note[0] = 0;
            return true;
        }
    }
    if (hit(x, y, 0, bottom_top(), width - 150, UI_FIELD_HEIGHT)) {
        confirm_focus = true;
        return true;
    }
    if (hit(x, y, width - 140, bottom_top(), 140, UI_FIELD_HEIGHT)) {
        start_install();
        return true;
    }
    return false;
}

bool install_panel_pending(void)
{
    return phase == 1;
}

void install_panel_run(void)
{
    if (phase != 1)
        return;
    phase = 0;
    run_now();
}

bool install_panel_focused(void)
{
    return confirm_focus;
}

bool install_panel_key(int key)
{
    if (!confirm_focus)
        return false;
    if (key == '\n')
        start_install();
    else if (key == 27)
        confirm_focus = false;
    else if (strlen(confirm.text) < 7 || key == '\b')
        ui_field_key(&confirm, key);
    return true;
}
