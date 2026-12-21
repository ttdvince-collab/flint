#include <stdarg.h>

#include "kernel.h"

static struct flint_wifi_info info;
static struct flint_wifi_network networks[WIFI_NETWORKS_MAX];

void wifi_set_state(int state, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vformat(info.status, sizeof(info.status), fmt, args);
    va_end(args);
    info.state = (uint8_t)state;
    kprintf("wifi: %s\n", info.status);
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

void wifi_scan_finished(void)
{
    wifi_set_state(WIFI_READY, "Found %d network%s. Pick one and type its password.", info.network_count,
                   info.network_count == 1 ? "" : "s");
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
        str_copy(info.ssid, request.ssid, sizeof(info.ssid));
        return iwl_connect(request.ssid, request.password);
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
