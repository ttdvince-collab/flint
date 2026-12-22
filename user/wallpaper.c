#include "desktop.h"

static uint32_t *pixels;
static char current[FLINT_NAME_MAX];

static uint32_t sample(const struct picture *picture, float x, float y)
{
    int x0 = (int)x;
    int y0 = (int)y;
    float fx = x - (float)x0;
    float fy = y - (float)y0;
    int x1 = x0 + 1 < picture->width ? x0 + 1 : x0;
    int y1 = y0 + 1 < picture->height ? y0 + 1 : y0;
    const uint32_t *row0 = picture->pixels + (size_t)y0 * picture->width;
    const uint32_t *row1 = picture->pixels + (size_t)y1 * picture->width;
    uint32_t top = ui_mix(row0[x0], row0[x1], (int)(fx * 256));
    uint32_t bottom = ui_mix(row1[x0], row1[x1], (int)(fx * 256));
    return ui_mix(top, bottom, (int)(fy * 256));
}

static void cover(const struct picture *picture, uint32_t *out, int width, int height)
{
    float scale_x = (float)picture->width / width;
    float scale_y = (float)picture->height / height;
    float scale = scale_x < scale_y ? scale_x : scale_y;
    float offset_x = (picture->width - width * scale) / 2;
    float offset_y = (picture->height - height * scale) / 2;
    for (int y = 0; y < height; y++) {
        float sy = offset_y + (y + 0.5f) * scale - 0.5f;
        sy = sy < 0 ? 0 : sy > picture->height - 1 ? (float)(picture->height - 1) : sy;
        for (int x = 0; x < width; x++) {
            float sx = offset_x + (x + 0.5f) * scale - 0.5f;
            sx = sx < 0 ? 0 : sx > picture->width - 1 ? (float)(picture->width - 1) : sx;
            out[(size_t)y * width + x] = sample(picture, sx, sy);
        }
    }
}

static void fill(const char *path, uint32_t *out, int width, int height)
{
    struct picture picture = { 0 };
    if (picture_load(path, &picture, 2560)) {
        cover(&picture, out, width, height);
        free(picture.pixels);
        return;
    }
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            out[(size_t)y * width + x] = ui_mix(0x1b2250, 0x0b0f24, y * 255 / height);
}

void wallpaper_apply(const char *path)
{
    if (!pixels)
        pixels = malloc((size_t)screen.width * screen.height * 4);
    if (!pixels)
        return;
    str_copy(current, path, sizeof(current));
    fill(path, pixels, screen.width, screen.height);
}

void wallpaper_init(void)
{
    char saved[FLINT_NAME_MAX];
    setting_load("wallpaper", saved, sizeof(saved));
    int fd = saved[0] ? open(saved, 0) : -1;
    if (fd >= 0)
        close(fd);
    else
        str_copy(saved, DEFAULT_WALLPAPER, sizeof(saved));
    wallpaper_apply(saved);
}

const char *wallpaper_current(void)
{
    return current;
}

void wallpaper_draw(struct surface *target)
{
    memcpy(target->pixels, pixels, (size_t)target->width * target->height * 4);
}

static void choice_name(const char *path, char *out, size_t size)
{
    const char *base = path;
    for (const char *c = path; *c; c++)
        if (*c == '/')
            base = c + 1;
    str_copy(out, base, size);
}

static bool add_choice(struct wallpaper_choice *out, int *count, int max, const char *path)
{
    if (*count >= max || !path[0])
        return false;
    for (int i = 0; i < *count; i++)
        if (!strcmp(out[i].path, path))
            return false;
    int fd = open(path, 0);
    if (fd < 0)
        return false;
    close(fd);
    choice_name(path, out[*count].name, sizeof(out[*count].name));
    str_copy(out[*count].path, path, sizeof(out[*count].path));
    (*count)++;
    return true;
}

int wallpaper_choices(struct wallpaper_choice *out, int max)
{
    int count = 0;
    if (add_choice(out, &count, max, DEFAULT_WALLPAPER))
        str_copy(out[count - 1].name, "Dunes", sizeof(out[0].name));
    if (add_choice(out, &count, max, STARS_WALLPAPER))
        str_copy(out[count - 1].name, "Stars", sizeof(out[0].name));
    char list[PICTURE_LIST_MAX];
    setting_load("wallpapers", list, sizeof(list));
    char path[FLINT_NAME_MAX];
    for (int i = 0; picture_list_get(list, i, path, sizeof(path)); i++)
        add_choice(out, &count, max, path);
    add_choice(out, &count, max, current);
    return count;
}

bool picture_list_get(const char *list, int index, char *out, size_t size)
{
    const char *start = list;
    for (int i = 0; i < index; i++) {
        while (*start && *start != '|')
            start++;
        if (!*start)
            return false;
        start++;
    }
    if (!*start)
        return false;
    size_t length = 0;
    while (start[length] && start[length] != '|')
        length++;
    if (length + 1 > size)
        length = size - 1;
    memcpy(out, start, length);
    out[length] = 0;
    return true;
}

void picture_list_add(const char *key, const char *path)
{
    char list[PICTURE_LIST_MAX];
    char next[PICTURE_LIST_MAX];
    setting_load(key, list, sizeof(list));
    str_copy(next, path, sizeof(next));
    char item[FLINT_NAME_MAX];
    for (int i = 0; picture_list_get(list, i, item, sizeof(item)); i++) {
        size_t used = strlen(next);
        if (!strcmp(item, path) || used + strlen(item) + 2 > sizeof(next))
            continue;
        next[used] = '|';
        str_copy(next + used + 1, item, sizeof(next) - used - 1);
    }
    setting_save(key, next);
}

bool wallpaper_thumbnail(const char *path, uint32_t *out, int width, int height)
{
    struct picture picture = { 0 };
    if (!picture_load(path, &picture, 1024))
        return false;
    cover(&picture, out, width, height);
    free(picture.pixels);
    return true;
}
