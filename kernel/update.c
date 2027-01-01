#include "kernel.h"

#define UPDATE_NAME "disk/update.tar"
#define VERSION_ENTRY "system/version.txt"
#define MARKER_NAME "system/installed-update.txt"

static size_t octal_size(const char *text)
{
    size_t value = 0;
    for (int i = 0; i < 12 && text[i] >= '0' && text[i] <= '7'; i++)
        value = value * 8 + (size_t)(text[i] - '0');
    return value;
}

static int version_value(const char *text, size_t length)
{
    int parts[3] = { 0, 0, 0 };
    int index = 0;
    size_t i = 0;
    for (; i < length && index < 3; i++) {
        if (text[i] >= '0' && text[i] <= '9')
            parts[index] = parts[index] * 10 + text[i] - '0';
        else if (text[i] == '.')
            index++;
        else
            break;
    }
    int beta = 999;
    for (; i + 4 <= length; i++) {
        if ((text[i] | 32) == 'd' && (text[i + 1] | 32) == 'e' && (text[i + 2] | 32) == 'v') {
            size_t n = i + 3;
            while (n < length && (text[n] == ' ' || text[n] == '-'))
                n++;
            beta = 0;
            while (n < length && text[n] >= '0' && text[n] <= '9')
                beta = beta * 10 + text[n++] - '0';
            break;
        }
        if ((text[i] | 32) == 'b' && (text[i + 1] | 32) == 'e' && (text[i + 2] | 32) == 't' &&
            (text[i + 3] | 32) == 'a') {
            size_t n = i + 4;
            while (n < length && (text[n] == ' ' || text[n] == '-'))
                n++;
            beta = 500;
            int number = 0;
            while (n < length && text[n] >= '0' && text[n] <= '9')
                number = number * 10 + text[n++] - '0';
            beta += number;
            break;
        }
    }
    return (parts[0] * 10000 + parts[1] * 100 + parts[2]) * 1000 + beta;
}

static bool archive_version(const uint8_t *data, size_t size, char *out, size_t out_size)
{
    const uint8_t *cursor = data;
    const uint8_t *end = data + size;
    while (cursor + 512 <= end && cursor[0]) {
        const char *name = (const char *)cursor;
        size_t length = octal_size(name + 124);
        if (name[0] == '.' && name[1] == '/')
            name += 2;
        if (!strcmp(name, VERSION_ENTRY) && cursor + 512 + length <= end) {
            size_t copy = length < out_size - 1 ? length : out_size - 1;
            memcpy(out, cursor + 512, copy);
            out[copy] = 0;
            for (size_t i = 0; i < copy; i++)
                if (out[i] == '\n' || out[i] == '\r')
                    out[i] = 0;
            return out[0] != 0;
        }
        cursor += 512 + ((length + 511) & ~(size_t)511);
    }
    return false;
}

void update_apply(void)
{
    struct file_node *node = fs_find(UPDATE_NAME);
    if (!node)
        return;
    char version[24];
    if (!archive_version(node->data, node->size, version, sizeof(version))) {
        kprintf("update: %s has no version, ignored\n", UPDATE_NAME);
    } else {
        fs_init(node->data, node->size);
        struct file_node *marker = fs_create(MARKER_NAME);
        if (marker) {
            fs_truncate(marker);
            fs_write(marker, 0, version, strlen(version));
            marker->dirty = false;
        }
        const char *kind = version_value(version, strlen(version)) < version_value(FLINT_VERSION, strlen(FLINT_VERSION))
                               ? "older"
                               : "chosen";
        kprintf("update: running the %s flint %s apps on the %s kernel\n", kind, version, FLINT_VERSION);
    }
    fs_unlink(UPDATE_NAME);
}
