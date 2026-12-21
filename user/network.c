#include "flint.h"
#include "network.h"

#define ROW 28
#define SHOWN 6

static struct flint_wifi_network networks[WIFI_NETWORKS_MAX];
static int network_count;
static int selected = -1;
static int first_shown;
static struct ui_field password = { "", true };
static bool password_focus;
static char note[112];
static uint64_t last_refresh;
static struct flint_wifi_info wifi;

static bool hit(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void refresh(void)
{
    if (uptime_ms() - last_refresh < 500 && last_refresh)
        return;
    last_refresh = uptime_ms();
    if (wifi_info(&wifi) < 0)
        wifi.state = WIFI_ABSENT;
    int count = wifi_networks(networks, WIFI_NETWORKS_MAX);
    network_count = count > 0 ? count : 0;
    if (selected >= network_count)
        selected = -1;
}

static void wired_text(char *out, size_t size)
{
    struct flint_net_info net;
    net_info(&net);
    char ip[16];
    format_ip(ip, sizeof(ip), net.ip);
    if (net.present && net.configured)
        format(out, size, "Online through %s, address %s", net.card, ip);
    else if (net.present)
        format(out, size, "%s found, waiting for an address", net.card);
    else
        str_copy(out, "No cable or USB tethering. Plug in a phone with USB tethering on to get online.", size);
}

int network_panel_height(void)
{
    return 120 + SHOWN * ROW + 90;
}

static int list_top(void)
{
    return 124;
}

static int bottom_top(void)
{
    return list_top() + SHOWN * ROW + 12;
}

void network_panel_draw(struct surface *s, int x, int y, int width, bool dark)
{
    refresh();
    uint32_t text = dark ? 0xffffff : 0x1d1d1f;
    uint32_t quiet = dark ? 0xd1d5db : 0x6e6e73;
    char line[160];
    ui_text(s, x, y, "Internet", &face_ui_bold, text);
    wired_text(line, sizeof(line));
    line[ui_fit(&face_small, line, width)] = 0;
    ui_text(s, x, y + 22, line, &face_small, quiet);
    ui_text(s, x, y + 50, wifi.chip[0] ? wifi.chip : "Wi-Fi", &face_ui_bold, text);
    const char *status = wifi.status[0] ? wifi.status : "No Wi-Fi chip found";
    for (int row = 0; row < 3 && *status; row++) {
        str_copy(line, status, sizeof(line));
        int fit = ui_fit(&face_small, line, width - 96);
        if (status[fit]) {
            int cut = fit;
            while (cut > 0 && line[cut] != ' ')
                cut--;
            if (cut > 0)
                fit = cut;
        }
        line[fit] = 0;
        ui_text(s, x, y + 72 + row * 15, line, &face_small, quiet);
        status += fit;
        while (*status == ' ')
            status++;
    }
    if (wifi.state == WIFI_STOPPED || wifi.state == WIFI_FAILED)
        ui_button(s, x + width - 86, y + 52, 86, wifi.state == WIFI_FAILED ? "Retry" : "Start", true);
    else if (wifi.state >= WIFI_STARTING)
        ui_button(s, x + width - 86, y + 52, 86, wifi.state == WIFI_SCANNING ? "Scanning" : "Scan", false);
    if (wifi.state < WIFI_STARTING)
        return;
    int top = y + list_top();
    if (!network_count) {
        ui_text(s, x, top + 6, wifi.state >= WIFI_READY ? "Press Scan to look for networks" : "No networks to show",
                &face_small, quiet);
    }
    for (int i = 0; i < SHOWN && first_shown + i < network_count; i++) {
        const struct flint_wifi_network *n = &networks[first_shown + i];
        int row = top + i * ROW;
        if (first_shown + i == selected)
            ui_round_rect(s, x - 6, row, width + 12, ROW - 2, 6, 0x2f7cf6);
        uint32_t color = first_shown + i == selected ? 0xffffff : text;
        char name[40];
        str_copy(name, n->ssid[0] ? n->ssid : "(hidden network)", sizeof(name));
        ui_text(s, x + 4, row + 5, name, &face_ui, color);
        format(line, sizeof(line), "%s%d dBm", n->secure ? "locked  " : "", n->signal);
        ui_text(s, x + width - ui_text_width(&face_small, line) - 4, row + 7, line, &face_small, color);
    }
    int bottom = y + bottom_top();
    ui_field_draw(s, x, bottom, width - 110, &password, "Wi-Fi password", password_focus);
    ui_button(s, x + width - 100, bottom, 100, "Connect", true);
    if (note[0])
        ui_text(s, x, bottom + 40, note, &face_small, dark ? 0xfca5a5 : 0xdc2626);
}


static void connect_selected(void)
{
    if (selected < 0 || selected >= network_count) {
        str_copy(note, "Pick a network first", sizeof(note));
        return;
    }
    struct flint_wifi_connect request;
    memset(&request, 0, sizeof(request));
    str_copy(request.ssid, networks[selected].ssid, sizeof(request.ssid));
    str_copy(request.password, password.text, sizeof(request.password));
    if (wifi_connect(&request) < 0)
        str_copy(note, "Connecting is not finished yet in this version of flint", sizeof(note));
    else
        format(note, sizeof(note), "Connecting to %s...", request.ssid);
}

bool network_panel_click(int x, int y, int width)
{
    password_focus = false;
    if ((wifi.state == WIFI_STOPPED || wifi.state == WIFI_FAILED) && hit(x, y, width - 86, 52, 86, UI_FIELD_HEIGHT)) {
        str_copy(note, "Starting Wi-Fi, the screen may pause for a few seconds...", sizeof(note));
        wifi_start();
        note[0] = 0;
        last_refresh = 0;
        return true;
    }
    if (wifi.state < WIFI_STARTING)
        return false;
    if (wifi.state >= WIFI_STARTING && hit(x, y, width - 86, 52, 86, UI_FIELD_HEIGHT)) {
        if (wifi_scan() < 0)
            str_copy(note, "Scanning is not finished yet in this version of flint", sizeof(note));
        else
            note[0] = 0;
        last_refresh = 0;
        return true;
    }
    for (int i = 0; i < SHOWN && first_shown + i < network_count; i++) {
        if (hit(x, y, -6, list_top() + i * ROW, width + 12, ROW - 2)) {
            selected = first_shown + i;
            password_focus = networks[selected].secure;
            note[0] = 0;
            return true;
        }
    }
    if (hit(x, y, 0, bottom_top(), width - 110, UI_FIELD_HEIGHT)) {
        password_focus = true;
        return true;
    }
    if (hit(x, y, width - 100, bottom_top(), 100, UI_FIELD_HEIGHT)) {
        connect_selected();
        return true;
    }
    return false;
}

bool network_panel_focused(void)
{
    return password_focus;
}

bool network_panel_key(int key)
{
    if (!password_focus)
        return false;
    if (key == '\n')
        connect_selected();
    else if (key == 27)
        password_focus = false;
    else
        ui_field_key(&password, key);
    return true;
}
