#include "desktop.h"
#include "http.h"

#define LABEL_MAX 40

struct zone {
    const char *name;
    int minutes;
};

static const struct zone zones[] = {
    { "Honolulu", -600 }, { "Anchorage", -540 }, { "Los Angeles", -480 }, { "Denver", -420 },
    { "Chicago", -360 },  { "New York", -300 },  { "Halifax", -240 },     { "Sao Paulo", -180 },
    { "Azores", -60 },    { "London", 0 },       { "Paris", 60 },         { "Cairo", 120 },
    { "Moscow", 180 },    { "Dubai", 240 },      { "Karachi", 300 },      { "Delhi", 330 },
    { "Dhaka", 360 },     { "Bangkok", 420 },    { "Singapore", 480 },    { "Tokyo", 540 },
    { "Sydney", 600 },    { "Auckland", 720 },
};

#define ZONE_COUNT ((int)(sizeof(zones) / sizeof(zones[0])))

static int offset_minutes;
static char label[LABEL_MAX] = "London";
static bool loaded;
static int hour24 = -1;

bool clock_24_hour(void)
{
    if (hour24 < 0) {
        char value[8];
        setting_load("clock24", value, sizeof(value));
        hour24 = value[0] == '1';
    }
    return hour24;
}

void clock_set_24_hour(bool on)
{
    hour24 = on;
    setting_save("clock24", on ? "1" : "0");
}

void format_time_of_day(char *out, size_t size, int seconds)
{
    int hour = seconds / 3600;
    int minute = seconds / 60 % 60;
    if (clock_24_hour()) {
        format(out, size, "%02d:%02d", hour, minute);
        return;
    }
    int twelve = hour % 12 ? hour % 12 : 12;
    format(out, size, "%d:%02d %s", twelve, minute, hour < 12 ? "AM" : "PM");
}

static int parse_int(const char **cursor)
{
    const char *p = *cursor;
    bool negative = *p == '-';
    p += negative || *p == '+';
    int value = 0;
    while (*p >= '0' && *p <= '9')
        value = value * 10 + *p++ - '0';
    *cursor = p;
    return negative ? -value : value;
}

static void ensure_loaded(void)
{
    if (loaded)
        return;
    loaded = true;
    char value[64];
    setting_load("timezone", value, sizeof(value));
    if (!value[0])
        return;
    const char *cursor = value;
    offset_minutes = parse_int(&cursor);
    while (*cursor == ' ')
        cursor++;
    str_copy(label, *cursor ? cursor : "Custom", sizeof(label));
}

void timezone_reload(void)
{
    hour24 = -1;
    loaded = false;
    offset_minutes = 0;
    str_copy(label, "London", sizeof(label));
}

void timezone_set(int minutes, const char *name)
{
    loaded = true;
    offset_minutes = minutes;
    str_copy(label, name, sizeof(label));
    char value[64];
    format(value, sizeof(value), "%d %s", minutes, name);
    setting_save("timezone", value);
}

uint64_t local_time(void)
{
    ensure_loaded();
    return (uint64_t)((int64_t)unix_time() + (int64_t)offset_minutes * 60);
}

void timezone_text(char *out, size_t size)
{
    ensure_loaded();
    int minutes = offset_minutes < 0 ? -offset_minutes : offset_minutes;
    char sign = offset_minutes < 0 ? '-' : '+';
    if (minutes % 60)
        format(out, size, "%s (UTC%c%d:%02d)", label, sign, minutes / 60, minutes % 60);
    else
        format(out, size, "%s (UTC%c%d)", label, sign, minutes / 60);
}

static int current_zone(void)
{
    ensure_loaded();
    for (int i = 0; i < ZONE_COUNT; i++)
        if (zones[i].minutes == offset_minutes && !strcmp(zones[i].name, label))
            return i;
    for (int i = 0; i < ZONE_COUNT; i++)
        if (zones[i].minutes >= offset_minutes)
            return i;
    return ZONE_COUNT - 1;
}

void timezone_step(int direction)
{
    int index = current_zone();
    bool exact = zones[index].minutes == offset_minutes && !strcmp(zones[index].name, label);
    if (!exact && direction > 0 && zones[index].minutes > offset_minutes)
        direction = 0;
    index = (index + direction + ZONE_COUNT) % ZONE_COUNT;
    timezone_set(zones[index].minutes, zones[index].name);
}

static const char *json_field(const char *body, const char *name)
{
    char key[32];
    format(key, sizeof(key), "\"%s\":", name);
    size_t length = strlen(key);
    for (const char *p = body; *p; p++)
        if (!strncmp(p, key, length))
            return p + length;
    return 0;
}

static void city_from_zone(const char *value, char *out, size_t size)
{
    const char *start = value;
    for (const char *p = value; *p && *p != '"'; p++)
        if (*p == '/')
            start = p + 1;
    size_t used = 0;
    while (*start && *start != '"' && used + 1 < size) {
        out[used++] = *start == '_' ? ' ' : *start;
        start++;
    }
    out[used] = 0;
}

bool timezone_detect(void)
{
    struct http_result result;
    if (!http_fetch("http://ip-api.com/json/?fields=status,timezone,offset", &result, 0, 0))
        return false;
    bool ok = false;
    if (result.status == 200 && result.body) {
        const char *zone = json_field(result.body, "timezone");
        const char *offset = json_field(result.body, "offset");
        if (zone && offset && *zone == '"') {
            char city[LABEL_MAX];
            city_from_zone(zone + 1, city, sizeof(city));
            const char *cursor = offset;
            int seconds = parse_int(&cursor);
            if (city[0] && seconds > -50400 && seconds < 50400) {
                timezone_set(seconds / 60, city);
                ok = true;
            }
        }
    }
    http_result_free(&result);
    return ok;
}
