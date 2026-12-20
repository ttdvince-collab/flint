#include <nanosvg.h>
#include <nanosvgrast.h>
#include <webp/decode.h>

#include "image.h"
#include "stb.h"

#define MAX_PIXELS (6 * 1024 * 1024)

static uint32_t blend_on_white(const uint8_t *rgba)
{
    uint32_t alpha = rgba[3];
    uint32_t r = (rgba[0] * alpha + 255 * (255 - alpha)) / 255;
    uint32_t g = (rgba[1] * alpha + 255 * (255 - alpha)) / 255;
    uint32_t b = (rgba[2] * alpha + 255 * (255 - alpha)) / 255;
    return r << 16 | g << 8 | b;
}

static uint32_t average(const uint8_t *rgba, int width, int x0, int x1, int y0, int y1)
{
    uint32_t sum[3] = { 0, 0, 0 };
    uint32_t count = 0;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            uint32_t color = blend_on_white(rgba + ((size_t)y * width + x) * 4);
            sum[0] += color >> 16;
            sum[1] += (color >> 8) & 0xff;
            sum[2] += color & 0xff;
            count++;
        }
    }
    return (sum[0] / count) << 16 | (sum[1] / count) << 8 | sum[2] / count;
}

static uint32_t *shrink(const uint8_t *rgba, int width, int height, int out_width, int out_height)
{
    uint32_t *pixels = malloc((size_t)out_width * out_height * 4);
    if (!pixels)
        return 0;
    for (int y = 0; y < out_height; y++) {
        int y0 = y * height / out_height;
        int y1 = (y + 1) * height / out_height;
        y1 = y1 > y0 ? y1 : y0 + 1;
        for (int x = 0; x < out_width; x++) {
            int x0 = x * width / out_width;
            int x1 = (x + 1) * width / out_width;
            pixels[(size_t)y * out_width + x] = average(rgba, width, x0, x1 > x0 ? x1 : x0 + 1, y0, y1);
        }
    }
    return pixels;
}

static bool store(struct picture *picture, const uint8_t *rgba, int width, int height, int max_width)
{
    int out_width = width > max_width ? max_width : width;
    int out_height = (int)((int64_t)height * out_width / width);
    out_height = out_height > 0 ? out_height : 1;
    picture->pixels = shrink(rgba, width, height, out_width, out_height);
    if (!picture->pixels)
        return false;
    picture->width = out_width;
    picture->height = out_height;
    picture->natural_width = width;
    picture->natural_height = height;
    return true;
}

static bool looks_like_svg(const char *data, size_t length)
{
    size_t limit = length < 1024 ? length : 1024;
    for (size_t i = 0; i + 4 <= limit; i++)
        if (!memcmp(data + i, "<svg", 4))
            return true;
    return false;
}

static bool decode_svg(struct picture *picture, const char *data, size_t length, int max_width)
{
    char *text = malloc(length + 1);
    if (!text)
        return false;
    memcpy(text, data, length);
    text[length] = 0;
    NSVGimage *svg = nsvgParse(text, "px", 96);
    free(text);
    if (!svg)
        return false;
    int width = svg->width >= 1 ? (int)svg->width : 300;
    int height = svg->height >= 1 ? (int)svg->height : 150;
    float scale = width > max_width ? (float)max_width / width : 1;
    width = (int)(width * scale);
    height = (int)(height * scale);
    bool ok = false;
    NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
    uint8_t *rgba = (int64_t)width * height <= MAX_PIXELS ? malloc((size_t)width * height * 4) : 0;
    if (rasterizer && rgba && width > 0 && height > 0) {
        nsvgRasterize(rasterizer, svg, 0, 0, scale, rgba, width, height, width * 4);
        ok = store(picture, rgba, width, height, max_width);
        picture->natural_width = (int)(width / scale);
        picture->natural_height = (int)(height / scale);
    }
    free(rgba);
    nsvgDeleteRasterizer(rasterizer);
    nsvgDelete(svg);
    return ok;
}

static bool decode_webp(struct picture *picture, const char *data, size_t length, int max_width)
{
    int width, height;
    if (!WebPGetInfo((const uint8_t *)data, length, &width, &height) || (int64_t)width * height > MAX_PIXELS)
        return false;
    uint8_t *rgba = WebPDecodeRGBA((const uint8_t *)data, length, &width, &height);
    if (!rgba)
        return false;
    bool ok = store(picture, rgba, width, height, max_width);
    WebPFree(rgba);
    return ok;
}

bool picture_decode(struct picture *picture, const char *data, size_t length, int max_width)
{
    if (looks_like_svg(data, length))
        return decode_svg(picture, data, length, max_width);
    if (length > 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4))
        return decode_webp(picture, data, length, max_width);
    int width, height, channels;
    const stbi_uc *bytes = (const stbi_uc *)data;
    if (!stbi_info_from_memory(bytes, (int)length, &width, &height, &channels) ||
        (int64_t)width * height > MAX_PIXELS)
        return false;
    stbi_uc *rgba = stbi_load_from_memory(bytes, (int)length, &width, &height, &channels, 4);
    if (!rgba)
        return false;
    bool ok = store(picture, rgba, width, height, max_width);
    stbi_image_free(rgba);
    return ok;
}

static uint32_t multiply_pixel(uint32_t a, uint32_t b)
{
    uint32_t result = 0;
    for (int shift = 0; shift < 24; shift += 8)
        result |= (((a >> shift) & 0xff) * ((b >> shift) & 0xff) / 255) << shift;
    return result;
}

void picture_draw(struct surface *s, int x, int y, int width, int height, const struct picture *picture, int clip_top,
                  bool multiply)
{
    for (int row = 0; row < height; row++) {
        int py = y + row;
        if (py < clip_top || py >= s->height)
            continue;
        const uint32_t *source = picture->pixels + (size_t)(row * picture->height / height) * picture->width;
        uint32_t *dest = s->pixels + (size_t)py * s->pitch;
        for (int column = 0; column < width; column++) {
            int px = x + column;
            if (px < 0 || px >= s->width)
                continue;
            uint32_t color = source[column * picture->width / width];
            dest[px] = multiply ? multiply_pixel(dest[px], color) : color;
        }
    }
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
