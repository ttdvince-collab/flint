#include "desktop.h"

static uint32_t *pixels;
static char current[FLINT_NAME_MAX];

bool image_file(const char *name)
{
    static const char *const extensions[] = { ".jpg", ".jpeg", ".png", ".gif", ".bmp" };
    size_t length = strlen(name);
    if (!strncmp(name, "bin/", 4))
        return false;
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        size_t ext = strlen(extensions[i]);
        if (length <= ext)
            continue;
        bool same = true;
        for (size_t j = 0; j < ext && same; j++) {
            char c = name[length - ext + j];
            same = (c >= 'A' && c <= 'Z' ? c + 32 : c) == extensions[i][j];
        }
        if (same)
            return true;
    }
    return false;
}

bool picture_load(const char *path, struct picture *picture, int max_width)
{
    int fd = open(path, 0);
    if (fd < 0)
        return false;
    size_t capacity = 65536;
    size_t length = 0;
    char *data = malloc(capacity);
    long count;
    while (data && (count = read(fd, data + length, capacity - length)) > 0) {
        length += (size_t)count;
        if (length == capacity) {
            char *grown = realloc(data, capacity * 2);
            if (!grown) {
                free(data);
                data = 0;
                break;
            }
            data = grown;
            capacity *= 2;
        }
    }
    close(fd);
    bool ok = data && picture_decode(picture, data, length, max_width);
    free(data);
    return ok;
}

static int glow(int x, int y, int cx, int cy, int radius)
{
    int64_t dx = x - cx;
    int64_t dy = y - cy;
    int64_t limit = (int64_t)radius * radius;
    int64_t d2 = dx * dx + dy * dy;
    if (d2 >= limit)
        return 0;
    int64_t t = 256 - d2 * 256 / limit;
    return (int)(t * t / 256);
}

static uint32_t aurora_pixel(int x, int y, int w, int h)
{
    uint32_t color = ui_mix(0x1b2250, 0x3a2a6b, y * 255 / h);
    color = ui_mix(color, 0xf472b6, glow(x, y, w / 5, h * 4 / 5, h * 3 / 4) * 3 / 4);
    color = ui_mix(color, 0x60a5fa, glow(x, y, w * 4 / 5, h / 5, h * 4 / 5) * 3 / 4);
    return ui_mix(color, 0xfbbf77, glow(x, y, w * 3 / 5, h + h / 6, h * 2 / 3) * 2 / 3);
}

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
    if (strcmp(path, AURORA_WALLPAPER) && picture_load(path, &picture, 2560)) {
        cover(&picture, out, width, height);
        free(picture.pixels);
        return;
    }
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            out[(size_t)y * width + x] = aurora_pixel(x, y, width, height);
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
    int fd = saved[0] && strcmp(saved, AURORA_WALLPAPER) ? open(saved, 0) : -1;
    if (fd >= 0)
        close(fd);
    else if (strcmp(saved, AURORA_WALLPAPER))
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

int wallpaper_choices(struct wallpaper_choice *out, int max)
{
    int count = 0;
    out[count++] = (struct wallpaper_choice){ "Stars", DEFAULT_WALLPAPER };
    out[count++] = (struct wallpaper_choice){ "Aurora", AURORA_WALLPAPER };
    char name[FLINT_NAME_MAX];
    for (int i = 0; count < max && readdir(i, name, sizeof(name)) >= 0; i++) {
        if (!image_file(name) || !strcmp(name, DEFAULT_WALLPAPER))
            continue;
        choice_name(name, out[count].name, sizeof(out[count].name));
        str_copy(out[count].path, name, sizeof(out[count].path));
        count++;
    }
    return count;
}

void wallpaper_thumbnail(const char *path, uint32_t *out, int width, int height)
{
    fill(path, out, width, height);
}
