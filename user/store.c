#include "desktop.h"
#include "http.h"

#define CATALOG "https://raw.githubusercontent.com/ttdvince-collab/flint/main/store/apps.txt"
#define APP_URL "https://raw.githubusercontent.com/ttdvince-collab/flint/main/store/%s.app"
#define APPS_MAX 12

struct store_app {
    char name[24];
    char title[32];
    char about[80];
};

static struct store_app apps[APPS_MAX];
static int app_count;

static void copy_field(const char *start, const char *end, char *out, size_t size)
{
    size_t length = (size_t)(end - start) < size - 1 ? (size_t)(end - start) : size - 1;
    memcpy(out, start, length);
    out[length] = 0;
}

static void parse_catalog(const char *text)
{
    app_count = 0;
    while (*text && app_count < APPS_MAX) {
        const char *end = text;
        while (*end && *end != '\n')
            end++;
        const char *first = text;
        while (first < end && *first != '|')
            first++;
        const char *second = first < end ? first + 1 : end;
        while (second < end && *second != '|')
            second++;
        if (first < end && second < end) {
            struct store_app *app = &apps[app_count++];
            copy_field(text, first, app->name, sizeof(app->name));
            copy_field(first + 1, second, app->title, sizeof(app->title));
            const char *about_end = end > second && end[-1] == '\r' ? end - 1 : end;
            copy_field(second + 1, about_end, app->about, sizeof(app->about));
        }
        text = *end ? end + 1 : end;
    }
}

static bool disk_mounted(void)
{
    struct flint_sysinfo info;
    sysinfo(&info);
    return info.disk_mounted;
}

static void app_path(int index, char *out, size_t size)
{
    format(out, size, "%s%s.app", disk_mounted() ? "disk/" : "", apps[index].name);
}

int store_refresh(char *status, size_t size)
{
    struct http_result result;
    if (!http_fetch(CATALOG, &result, 0, 0)) {
        format(status, size, "Could not reach the App Store: %s", result.error);
        return 0;
    }
    if (result.status == 200 && result.body)
        parse_catalog(result.body);
    http_result_free(&result);
    if (!app_count)
        str_copy(status, "The App Store has no apps right now.", size);
    else
        format(status, size, "%d apps from the flint App Store.", app_count);
    return app_count;
}

int store_count(void)
{
    return app_count;
}

const char *store_title(int index)
{
    return apps[index].title;
}

const char *store_about(int index)
{
    return apps[index].about;
}

bool store_installed(int index)
{
    char path[FLINT_NAME_MAX];
    app_path(index, path, sizeof(path));
    int fd = open(path, 0);
    if (fd < 0)
        return false;
    close(fd);
    return true;
}

bool store_install(int index, char *status, size_t size)
{
    char url[160];
    format(url, sizeof(url), APP_URL, apps[index].name);
    format(status, size, "Downloading %s...", apps[index].title);
    desktop_present_now();
    struct http_result result;
    if (!http_fetch(url, &result, 0, 0)) {
        format(status, size, "Download failed: %s", result.error);
        return false;
    }
    bool good = result.status == 200 && result.body_length > 4 && !memcmp(result.body, "\x7f" "ELF", 4);
    char path[FLINT_NAME_MAX];
    app_path(index, path, sizeof(path));
    int fd = good ? open(path, FLINT_O_CREATE) : -1;
    bool ok = fd >= 0 && write(fd, result.body, result.body_length) == (long)result.body_length;
    if (fd >= 0)
        close(fd);
    http_result_free(&result);
    if (!ok) {
        format(status, size, "Could not install %s.", apps[index].title);
        return false;
    }
    format(status, size, disk_mounted() ? "%s is installed." : "%s is installed until shutdown (no FLINT disk).",
           apps[index].title);
    return true;
}

void store_open(int index)
{
    char path[FLINT_NAME_MAX];
    app_path(index, path, sizeof(path));
    spawn(path, apps[index].name);
}

void store_remove(int index, char *status, size_t size)
{
    char path[FLINT_NAME_MAX];
    app_path(index, path, sizeof(path));
    unlink(path);
    format(status, size, "%s was removed.", apps[index].title);
}
