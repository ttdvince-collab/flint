#include "desktop.h"
#include "http.h"

#define RELEASES "https://api.github.com/repos/ttdvince-collab/flint/releases?per_page=30"
#define DOWNLOAD "https://github.com/ttdvince-collab/flint/releases/download/%s/flint-update.tar"
#define UPDATE_PATH "disk/update.tar"
#define MARKER_PATH "system/installed-update.txt"
#define RELEASES_MAX 30
#define TAG_MAX 24

struct release {
    char tag[TAG_MAX];
    int minimum_mb;
};

static struct release releases[RELEASES_MAX];
static int release_count;
static int selected;
static bool downloaded;

static int version_value(const char *text)
{
    int parts[3] = { 0, 0, 0 };
    int index = 0;
    if (*text == 'v')
        text++;
    for (; *text && index < 3; text++) {
        if (*text >= '0' && *text <= '9')
            parts[index] = parts[index] * 10 + *text - '0';
        else if (*text == '.')
            index++;
        else
            break;
    }
    int beta = 999;
    for (; *text; text++) {
        if ((text[0] | 32) == 'd' && (text[1] | 32) == 'e' && (text[2] | 32) == 'v') {
            const char *n = text + 3;
            while (*n == ' ' || *n == '-')
                n++;
            beta = 0;
            while (*n >= '0' && *n <= '9')
                beta = beta * 10 + *n++ - '0';
            break;
        }
        if ((text[0] == 'b' || text[0] == 'B') && (text[1] == 'e' || text[1] == 'E') &&
            (text[2] == 't' || text[2] == 'T') && (text[3] == 'a' || text[3] == 'A')) {
            const char *n = text + 4;
            while (*n == ' ' || *n == '-')
                n++;
            int number = 0;
            while (*n >= '0' && *n <= '9')
                number = number * 10 + *n++ - '0';
            beta = 500 + number;
            break;
        }
    }
    return (parts[0] * 10000 + parts[1] * 100 + parts[2]) * 1000 + beta;
}

static const char *bare(const char *tag)
{
    return tag[0] == 'v' ? tag + 1 : tag;
}

static const char *find_text(const char *start, const char *end, const char *needle)
{
    size_t length = strlen(needle);
    for (const char *p = start; p + length <= end; p++) {
        size_t i = 0;
        while (i < length && (p[i] | 32) == (needle[i] | 32))
            i++;
        if (i == length)
            return p;
    }
    return 0;
}

static int read_minimum(const char *start, const char *end)
{
    const char *found = find_text(start, end, "minimum memory:");
    if (!found)
        return 0;
    found += 15;
    while (found < end && *found == ' ')
        found++;
    int value = 0;
    while (found < end && *found >= '0' && *found <= '9')
        value = value * 10 + *found++ - '0';
    return value;
}

static bool development_tag(const char *tag)
{
    for (const char *c = tag; *c; c++)
        if ((c[0] | 32) == 'd' && (c[1] | 32) == 'e' && (c[2] | 32) == 'v')
            return true;
    return false;
}

static void parse_releases(const char *body)
{
    release_count = 0;
    const char *end = body + strlen(body);
    const char *cursor = find_text(body, end, "\"tag_name\":");
    while (cursor && release_count < RELEASES_MAX) {
        const char *value = cursor + 11;
        while (*value == ' ')
            value++;
        const char *next = find_text(value, end, "\"tag_name\":");
        const char *limit = next ? next : end;
        if (*value == '"') {
            struct release *release = &releases[release_count];
            size_t used = 0;
            for (value++; *value && *value != '"' && used + 1 < TAG_MAX; value++)
                release->tag[used++] = *value;
            release->tag[used] = 0;
            release->minimum_mb = read_minimum(value, limit);
            if (used && (!development_tag(release->tag) || account_admin(session_user())))
                release_count++;
        }
        cursor = next;
    }
}

static int memory_mb(void)
{
    struct flint_sysinfo info;
    sysinfo(&info);
    return (int)(info.memory_total >> 20);
}

static bool disk_mounted(void)
{
    struct flint_sysinfo info;
    sysinfo(&info);
    return info.disk_mounted;
}

int update_refresh(char *status, size_t size)
{
    struct http_result result;
    if (!http_fetch(RELEASES, &result, 0, 0)) {
        format(status, size, "Could not reach GitHub: %s", result.error);
        return 0;
    }
    if (result.status == 200 && result.body)
        parse_releases(result.body);
    http_result_free(&result);
    if (!release_count) {
        str_copy(status, "GitHub did not list any flint releases.", size);
        return 0;
    }
    selected = 0;
    if (version_value(releases[0].tag) > version_value(FLINT_VERSION))
        format(status, size, "flint %s is available.", bare(releases[0].tag));
    else
        str_copy(status, "You have the newest flint. Older versions are listed too.", size);
    return release_count;
}

void update_step(int direction)
{
    if (release_count)
        selected = (selected + direction + release_count) % release_count;
}

void update_choice_text(char *out, size_t size)
{
    if (!release_count) {
        str_copy(out, "No versions loaded", size);
        return;
    }
    const struct release *release = &releases[selected];
    int difference = version_value(release->tag) - version_value(FLINT_VERSION);
    const char *note = difference > 0 ? (selected == 0 ? "newest" : "newer") : difference < 0 ? "older" : "this version";
    format(out, size, "flint %s (%s)", bare(release->tag), note);
}

static void show_progress(void *context, const char *message)
{
    format(context, 96, "Downloading: %s", message);
    desktop_present_now();
}

int update_install(char *status, size_t size, bool force)
{
    if (!release_count) {
        str_copy(status, "Check for updates first.", size);
        return 0;
    }
    if (!disk_mounted()) {
        str_copy(status, "Installing a version needs a FLINT disk to keep it on.", size);
        return 0;
    }
    const struct release *release = &releases[selected];
    if (!force && release->minimum_mb && memory_mb() + 64 < release->minimum_mb) {
        format(status, size, "flint %s needs %d MB of memory, this device has %d MB. It may lag.", bare(release->tag),
               release->minimum_mb, memory_mb());
        return -1;
    }
    char url[160];
    format(url, sizeof(url), DOWNLOAD, release->tag);
    struct http_result result;
    str_copy(status, "Downloading...", size);
    desktop_present_now();
    bool fetched = http_fetch(url, &result, show_progress, status);
    if (!fetched || result.status != 200 || result.body_length < 1024) {
        if (fetched) {
            format(status, size, "flint %s has no update package to download.", bare(release->tag));
            http_result_free(&result);
        } else {
            format(status, size, "Download failed: %s", result.error);
        }
        return 0;
    }
    str_copy(status, "Saving to the disk, this can take a few minutes...", size);
    desktop_present_now();
    uint32_t saved = become_system();
    int fd = open(UPDATE_PATH, FLINT_O_CREATE);
    bool ok = fd >= 0 && write(fd, result.body, result.body_length) == (long)result.body_length;
    if (fd >= 0)
        close(fd);
    if (!ok)
        unlink(UPDATE_PATH);
    return_from_system(saved);
    http_result_free(&result);
    if (!ok) {
        str_copy(status, "Could not save the version to the disk.", size);
        return 0;
    }
    downloaded = true;
    format(status, size, "flint %s is ready. Restart to switch to it.", bare(release->tag));
    return 1;
}

bool update_ready(void)
{
    return downloaded;
}

bool update_installed(char *version, size_t size)
{
    version[0] = 0;
    uint32_t saved = become_system();
    int fd = open(MARKER_PATH, 0);
    return_from_system(saved);
    if (fd < 0)
        return false;
    long count = read(fd, version, size - 1);
    close(fd);
    version[count > 0 ? count : 0] = 0;
    return version[0] != 0;
}

void update_remove(char *status, size_t size)
{
    uint32_t saved = become_system();
    unlink(UPDATE_PATH);
    return_from_system(saved);
    downloaded = false;
    str_copy(status, "Restart to go back to the version on the boot disk.", size);
}

void factory_reset(void)
{
    become_system();
    char names[64][FLINT_NAME_MAX];
    int count = 0;
    char name[FLINT_NAME_MAX];
    for (int i = 0; count < 64 && readdir(i, name, sizeof(name)) >= 0; i++)
        if (!strncmp(name, "disk/", 5) || !strcmp(name, "accounts.cfg") || !strcmp(name, "settings.cfg"))
            str_copy(names[count++], name, FLINT_NAME_MAX);
    for (int i = 0; i < count; i++)
        unlink(names[i]);
    unlink(UPDATE_PATH);
    power(POWER_REBOOT);
}

int update_downgrade(char *status, size_t size)
{
    if (!disk_mounted()) {
        str_copy(status, "Download the newest flint from github.com/ttdvince-collab/flint.", size);
        return 0;
    }
    str_copy(status, "Looking for the newest release...", size);
    desktop_present_now();
    if (!update_refresh(status, size))
        return 0;
    selected = 0;
    while (selected < release_count && version_value(releases[selected].tag) % 1000 != 999)
        selected++;
    if (selected == release_count) {
        str_copy(status, "GitHub did not list a full release to go back to.", size);
        selected = 0;
        return 0;
    }
    int result = update_install(status, size, true);
    if (result > 0) {
        str_copy(status, "Restarting into the release...", size);
        desktop_present_now();
        power(POWER_REBOOT);
    }
    return result;
}
