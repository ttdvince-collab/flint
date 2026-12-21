#include <stdarg.h>

#include "kernel.h"

static struct flint_wifi_info info;
static struct flint_wifi_network networks[WIFI_NETWORKS_MAX];

#define SAVED_MAX 16
#define SAVED_NODE "disk/wifi-networks.cfg"
#define SAVED_FILE "wifi-networks.cfg"

struct saved_network {
    char ssid[33];
    char password[64];
};

static struct saved_network saved[SAVED_MAX];
static int saved_count;
static bool saved_loaded;
static char pending_ssid[33];
static char pending_password[64];
static bool pending_save;
static bool auto_pending;

static void load_saved(void)
{
    if (saved_loaded)
        return;
    saved_loaded = true;
    struct file_node *node = fs_find(SAVED_NODE);
    if (!node || !node->data)
        return;
    const char *cursor = (const char *)node->data;
    const char *end = cursor + node->size;
    while (cursor < end && saved_count < SAVED_MAX) {
        const char *line = cursor;
        while (cursor < end && *cursor != '\n')
            cursor++;
        const char *tab = line;
        while (tab < cursor && *tab != '\t')
            tab++;
        if (tab < cursor && tab - line <= 32 && cursor - tab - 1 <= 63) {
            struct saved_network *entry = &saved[saved_count++];
            memset(entry, 0, sizeof(*entry));
            memcpy(entry->ssid, line, (size_t)(tab - line));
            memcpy(entry->password, tab + 1, (size_t)(cursor - tab - 1));
        }
        if (cursor < end)
            cursor++;
    }
}

static void store_saved(void)
{
    static char text[SAVED_MAX * 100];
    size_t used = 0;
    for (int i = 0; i < saved_count; i++)
        used += (size_t)format(text + used, sizeof(text) - used, "%s\t%s\n", saved[i].ssid, saved[i].password);
    struct file_node *node = fs_create(SAVED_NODE);
    if (!node)
        return;
    node->owner = FLINT_ROOT;
    node->mode = FLINT_MODE_PRIVATE;
    fs_truncate(node);
    fs_write(node, 0, text, used);
    node->dirty = false;
    if (fat_owns(SAVED_NODE) && !fat_save(SAVED_FILE, (const uint8_t *)text, used))
        kprintf("wifi: could not save the network list\n");
}

static void remember_network(const char *ssid, const char *password)
{
    load_saved();
    struct saved_network entry;
    memset(&entry, 0, sizeof(entry));
    str_copy(entry.ssid, ssid, sizeof(entry.ssid));
    str_copy(entry.password, password, sizeof(entry.password));
    int found = saved_count < SAVED_MAX ? saved_count : SAVED_MAX - 1;
    for (int i = 0; i < saved_count; i++)
        if (!strcmp(saved[i].ssid, ssid))
            found = i;
    for (int i = found; i > 0; i--)
        saved[i] = saved[i - 1];
    saved[0] = entry;
    if (found == saved_count)
        saved_count++;
    store_saved();
    kprintf("wifi: saved %s for next time\n", ssid);
}

bool wifi_connected(void)
{
    return info.state == WIFI_CONNECTED;
}

void wifi_set_state(int state, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vformat(info.status, sizeof(info.status), fmt, args);
    va_end(args);
    info.state = (uint8_t)state;
    kprintf("wifi: %s\n", info.status);
    if (state == WIFI_CONNECTED && pending_save) {
        pending_save = false;
        remember_network(pending_ssid, pending_password);
    }
    if (state != WIFI_CONNECTED && state != WIFI_CONNECTING)
        pending_save = false;
}

void wifi_set_chip(const char *name)
{
    str_copy(info.chip, name, sizeof(info.chip));
}

void wifi_add_network(const char *ssid, int signal, bool secure, int channel)
{
    for (int i = 0; i < info.network_count; i++) {
        if (!strcmp(networks[i].ssid, ssid)) {
            if (signal > networks[i].signal)
                networks[i].signal = (int8_t)signal;
            return;
        }
    }
    if (info.network_count >= WIFI_NETWORKS_MAX)
        return;
    struct flint_wifi_network *network = &networks[info.network_count++];
    str_copy(network->ssid, ssid, sizeof(network->ssid));
    network->signal = (int8_t)signal;
    network->secure = secure;
    network->channel = (uint8_t)channel;
}

static bool connect_to(const char *ssid, const char *password)
{
    str_copy(info.ssid, ssid, sizeof(info.ssid));
    str_copy(pending_ssid, ssid, sizeof(pending_ssid));
    str_copy(pending_password, password, sizeof(pending_password));
    pending_save = true;
    if (iwl_connect(ssid, password) < 0) {
        pending_save = false;
        return false;
    }
    return true;
}

void wifi_scan_finished(void)
{
    wifi_set_state(WIFI_READY, "Found %d network%s. Pick one and type its password.", info.network_count,
                   info.network_count == 1 ? "" : "s");
    if (!auto_pending)
        return;
    auto_pending = false;
    load_saved();
    for (int i = 0; i < saved_count; i++) {
        for (int n = 0; n < info.network_count; n++) {
            if (!strcmp(networks[n].ssid, saved[i].ssid)) {
                kprintf("wifi: joining saved network %s\n", saved[i].ssid);
                if (connect_to(saved[i].ssid, saved[i].password))
                    return;
            }
        }
    }
}

void wifi_autostart(void)
{
    if (info.state != WIFI_STOPPED)
        return;
    kprintf("boot: starting wi-fi\n");
    iwl_start();
    if (info.state < WIFI_READY)
        return;
    load_saved();
    info.network_count = 0;
    auto_pending = saved_count > 0;
    if (iwl_scan() < 0)
        auto_pending = false;
}

void wifi_poll(void)
{
    if (info.state >= WIFI_READY)
        iwl_poll();
}

void wifi_init(void)
{
    info.state = WIFI_ABSENT;
    str_copy(info.status, "No Wi-Fi chip found", sizeof(info.status));
    iwl_probe();
}

int64_t wifi_call(int op, void *argument, size_t size)
{
    switch (op) {
    case WIFI_INFO:
        if (size < sizeof(info))
            return -1;
        memcpy(argument, &info, sizeof(info));
        return 0;
    case WIFI_SCAN:
        if (info.state < WIFI_READY || info.state == WIFI_CONNECTING || info.state == WIFI_SCANNING)
            return -1;
        info.network_count = 0;
        return iwl_scan();
    case WIFI_NETWORKS: {
        int count = (int)(size / sizeof(struct flint_wifi_network));
        if (count > info.network_count)
            count = info.network_count;
        memcpy(argument, networks, (size_t)count * sizeof(struct flint_wifi_network));
        return count;
    }
    case WIFI_CONNECT: {
        if (size < sizeof(struct flint_wifi_connect) || info.state < WIFI_READY)
            return -1;
        struct flint_wifi_connect request = *(struct flint_wifi_connect *)argument;
        request.ssid[sizeof(request.ssid) - 1] = 0;
        request.password[sizeof(request.password) - 1] = 0;
        auto_pending = false;
        return connect_to(request.ssid, request.password) ? 0 : -1;
    }
    case WIFI_START:
        if (info.state != WIFI_STOPPED && info.state != WIFI_FAILED)
            return -1;
        iwl_start();
        return 0;
    case WIFI_DISCONNECT:
        info.ssid[0] = 0;
        if (info.state >= WIFI_CONNECTING)
            iwl_disconnect();
        return 0;
    default:
        return -1;
    }
}
