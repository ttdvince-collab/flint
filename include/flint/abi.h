#pragma once

#include <stdint.h>

#define FLINT_VERSION "0.9.6 Beta 2"

enum flint_syscall {
    SYS_EXIT,
    SYS_WRITE,
    SYS_READ,
    SYS_OPEN,
    SYS_CLOSE,
    SYS_READDIR,
    SYS_UNLINK,
    SYS_SPAWN,
    SYS_WAIT,
    SYS_YIELD,
    SYS_SLEEP,
    SYS_GETPID,
    SYS_UPTIME,
    SYS_ALLOC,
    SYS_FB_INFO,
    SYS_FB_PRESENT,
    SYS_POLL_EVENT,
    SYS_CONSOLE_READ,
    SYS_PROC_LIST,
    SYS_SYSINFO,
    SYS_NET_INFO,
    SYS_DNS_RESOLVE,
    SYS_TCP_CONNECT,
    SYS_TCP_STATUS,
    SYS_TCP_SEND,
    SYS_TCP_RECV,
    SYS_TCP_CLOSE,
    SYS_TIME,
    SYS_RANDOM,
    SYS_WIN_CREATE,
    SYS_WIN_DESTROY,
    SYS_WIN_PRESENT,
    SYS_WIN_POLL,
    SYS_WIN_SEND,
    SYS_WIN_LIST,
    SYS_WIN_BLIT,
    SYS_DEVICES,
    SYS_POWER,
    SYS_AUDIO,
    SYS_PANIC,
    SYS_USER,
    SYS_CHMOD,
    SYS_CHOWN,
    SYS_STAT,
    SYS_WIFI,
    SYS_INSTALL,
    SYS_COUNT
};

#define FLINT_AGAIN (-2)

enum flint_tcp_state {
    TCP_FREE,
    TCP_SYN_SENT,
    TCP_ESTABLISHED,
    TCP_CLOSE_WAIT,
    TCP_CLOSING,
    TCP_RESET
};

struct flint_net_info {
    uint8_t mac[6];
    uint8_t present;
    uint8_t configured;
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns;
    char card[24];
};

#define FLINT_O_CREATE 1
#define FLINT_ROOT 0
#define FLINT_OWNER_READ 1
#define FLINT_OWNER_WRITE 2
#define FLINT_OTHER_READ 4
#define FLINT_OTHER_WRITE 8
#define FLINT_MODE_PRIVATE (FLINT_OWNER_READ | FLINT_OWNER_WRITE)
#define FLINT_MODE_SHARED (FLINT_MODE_PRIVATE | FLINT_OTHER_READ)
#define FLINT_MODE_PUBLIC (FLINT_MODE_SHARED | FLINT_OTHER_WRITE)

enum flint_user_op {
    USER_GET_UID,
    USER_GET_EUID,
    USER_SET_EUID,
    USER_SET_UID
};

#define WIFI_NETWORKS_MAX 32

enum flint_wifi_op {
    WIFI_INFO,
    WIFI_SCAN,
    WIFI_NETWORKS,
    WIFI_CONNECT,
    WIFI_DISCONNECT,
    WIFI_START
};

enum flint_wifi_state {
    WIFI_ABSENT,
    WIFI_UNSUPPORTED,
    WIFI_FAILED,
    WIFI_STOPPED,
    WIFI_STARTING,
    WIFI_READY,
    WIFI_SCANNING,
    WIFI_CONNECTING,
    WIFI_CONNECTED
};

struct flint_wifi_info {
    uint8_t state;
    uint8_t network_count;
    uint16_t reserved;
    char chip[48];
    char status[112];
    char ssid[33];
};

struct flint_wifi_network {
    char ssid[33];
    int8_t signal;
    uint8_t secure;
    uint8_t channel;
};

struct flint_power_status {
    uint8_t lid_present;
    uint8_t lid_open;
    uint8_t battery_present;
    uint8_t battery_percent;
    uint8_t charging;
    uint8_t ac_present;
    uint8_t ac_online;
    uint8_t reserved;
};

enum flint_install_op {
    INSTALL_DISKS,
    INSTALL_RUN,
};

#define INSTALL_DISKS_MAX 8

struct flint_disk {
    char name[16];
    uint64_t bytes;
    uint8_t booted;
    uint8_t reserved[7];
};

struct flint_install {
    int32_t disk;
    char confirm[8];
    char message[112];
};

struct flint_wifi_connect {
    char ssid[33];
    char password[64];
};

struct flint_stat {
    uint64_t size;
    uint32_t owner;
    uint32_t mode;
};

#define FLINT_DEVICE_NAME 64

enum flint_audio { AUDIO_WRITE, AUDIO_PENDING, AUDIO_STOP };

enum flint_power {
    POWER_REBOOT,
    POWER_OFF,
    POWER_STATUS,
    POWER_SLEEP,
    POWER_WAKE,
    POWER_SAFE
};

#define FLINT_NAME_MAX 64

enum flint_event_type {
    EVENT_NONE,
    EVENT_KEY,
    EVENT_MOUSE,
    EVENT_CLOSE
};

enum flint_key {
    KEY_UP = 0x100,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
    KEY_HOME,
    KEY_END,
    KEY_DELETE
};

#define MOUSE_LEFT 1
#define MOUSE_RIGHT 2
#define MOUSE_MIDDLE 4

struct flint_event {
    int32_t type;
    int32_t key;
    int32_t x;
    int32_t y;
    int32_t dx;
    int32_t dy;
    int32_t buttons;
    int32_t wheel;
};

#define WINDOW_TITLE_MAX 32

struct flint_window_info {
    int32_t id;
    int32_t owner;
    int32_t width;
    int32_t height;
    uint32_t version;
    char title[WINDOW_TITLE_MAX];
};

struct flint_fb_info {
    uint32_t width;
    uint32_t height;
};

enum flint_proc_state {
    PROC_UNUSED,
    PROC_READY,
    PROC_RUNNING,
    PROC_SLEEPING,
    PROC_WAITING,
    PROC_DEAD
};

struct flint_proc_info {
    int32_t pid;
    int32_t state;
    char name[32];
    int32_t cpu;
    int32_t switches;
};

struct flint_sysinfo {
    uint64_t memory_total;
    uint64_t memory_used;
    uint64_t uptime_ms;
    uint32_t process_count;
    uint32_t file_count;
    uint32_t disk_mounted;
    uint32_t cpu_count;
};
