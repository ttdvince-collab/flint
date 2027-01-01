#include <bearssl.h>

#include "fli.h"

/* A .fli is a ustar archive with app.txt first, then program (an ELF) or main.js,
   and an optional icon.png. */

#define BLOCK 512
#define FOOTER_MAGIC "FLIINFO1"
#define FOOTER_SIZE 12

static const char damaged[] = "This .fli file is damaged.";

static bool parse_octal(const uint8_t *text, size_t length, size_t *out)
{
    size_t value = 0;
    size_t i = 0;
    while (i < length && text[i] == ' ')
        i++;
    size_t first = i;
    for (; i < length && text[i] >= '0' && text[i] <= '7'; i++) {
        if (value > FLI_MAX_SIZE)
            return false;
        value = value * 8 + (size_t)(text[i] - '0');
    }
    *out = value;
    return i > first && (i == length || !text[i] || text[i] == ' ');
}

static bool header_valid(const uint8_t *header)
{
    size_t expected;
    size_t sum = 0;
    for (int i = 0; i < BLOCK; i++)
        sum += i >= 148 && i < 156 ? ' ' : header[i];
    return !memcmp(header + 257, "ustar", 5) && parse_octal(header + 148, 8, &expected) && expected == sum;
}

bool fli_detect(const void *data, size_t size)
{
    return size >= BLOCK && !memcmp(data, "app.txt", 8) && header_valid(data);
}

static bool valid_name(const char *name)
{
    if (!name[0] || name[0] == '-')
        return false;
    for (const char *c = name; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
            return false;
    return true;
}

static bool copy_value(const char *start, const char *end, char *out, size_t size)
{
    size_t length = (size_t)(end - start);
    if (length >= size || out[0])
        return false;
    for (size_t i = 0; i < length; i++)
        if ((unsigned char)start[i] < 32 || start[i] == 127)
            return false;
    memcpy(out, start, length);
    out[length] = 0;
    return true;
}

static void trim(const char **start, const char **end)
{
    while (*start < *end && (**start == ' ' || **start == '\t'))
        (*start)++;
    while (*end > *start && ((*end)[-1] == ' ' || (*end)[-1] == '\t' || (*end)[-1] == '\r'))
        (*end)--;
}

static bool key_is(const char *start, const char *end, const char *key)
{
    return (size_t)(end - start) == strlen(key) && !memcmp(start, key, strlen(key));
}

static bool parse_info(const char *text, size_t size, struct fli_info *info, char format_text[8], char hash[65])
{
    const char *cursor = text;
    const char *limit = text + size;
    memset(info, 0, sizeof(*info));
    format_text[0] = 0;
    hash[0] = 0;
    while (cursor < limit) {
        const char *key = cursor;
        while (cursor < limit && *cursor != '\n')
            cursor++;
        const char *end = cursor;
        if (cursor < limit)
            cursor++;
        const char *equals = key;
        while (equals < end && *equals != '=')
            equals++;
        if (equals == end)
            continue;
        const char *key_end = equals;
        const char *value = equals + 1;
        trim(&key, &key_end);
        trim(&value, &end);
        bool ok = true;
        if (key_is(key, key_end, "format"))
            ok = copy_value(value, end, format_text, 8);
        else if (key_is(key, key_end, "name"))
            ok = copy_value(value, end, info->name, sizeof(info->name));
        else if (key_is(key, key_end, "title"))
            ok = copy_value(value, end, info->title, sizeof(info->title));
        else if (key_is(key, key_end, "version"))
            ok = copy_value(value, end, info->version, sizeof(info->version));
        else if (key_is(key, key_end, "author"))
            ok = copy_value(value, end, info->author, sizeof(info->author));
        else if (key_is(key, key_end, "about"))
            ok = copy_value(value, end, info->about, sizeof(info->about));
        else if (key_is(key, key_end, "sha256"))
            ok = copy_value(value, end, hash, 65);
        if (!ok)
            return false;
    }
    return valid_name(info->name) && info->title[0] && info->version[0] && info->author[0];
}

static bool valid_program(const uint8_t *data, size_t size)
{
    return size >= 64 && !memcmp(data, "\x7f" "ELF", 4) && data[4] == 2 && data[16] == 2 && !data[17] &&
           data[18] == 0x3e && !data[19];
}

static bool valid_script(const uint8_t *data, size_t size)
{
    if (!size || size > FLI_SCRIPT_MAX)
        return false;
    for (size_t i = 0; i < size; i++)
        if (!data[i])
            return false;
    return true;
}

static void hash_text(const struct fli_package *package, char out[65])
{
    br_sha256_context context;
    uint8_t hash[32];
    br_sha256_init(&context);
    br_sha256_update(&context, package->program, package->program_size);
    br_sha256_update(&context, package->icon, package->icon_size);
    br_sha256_out(&context, hash);
    for (int i = 0; i < 64; i++)
        out[i] = "0123456789abcdef"[(hash[i / 2] >> (i % 2 ? 0 : 4)) & 15];
    out[64] = 0;
}

bool fli_parse(const void *data, size_t size, struct fli_package *package, const char **error)
{
    const uint8_t *bytes = data;
    const char *manifest = 0;
    size_t manifest_size = 0;
    memset(package, 0, sizeof(*package));
    if (size > FLI_MAX_SIZE) {
        *error = "This .fli file is larger than 8 MB.";
        return false;
    }
    if (!fli_detect(data, size)) {
        *error = "This is not a .fli app.";
        return false;
    }
    *error = damaged;
    for (size_t at = 0; size - at >= BLOCK && bytes[at];) {
        const uint8_t *header = bytes + at;
        size_t length;
        if (!header_valid(header) || !parse_octal(header + 124, 12, &length))
            return false;
        at += BLOCK;
        if (length > size - at)
            return false;
        const uint8_t *body = bytes + at;
        const char *name = (const char *)header;
        if (header[156] == '0' || !header[156]) {
            if (!memcmp(name, "app.txt", 8)) {
                if (manifest)
                    return false;
                manifest = (const char *)body;
                manifest_size = length;
            } else if (!memcmp(name, "program", 8) || !memcmp(name, "main.js", 8)) {
                if (package->program)
                    return false;
                package->script = name[0] == 'm';
                package->program = body;
                package->program_size = length;
            } else if (!memcmp(name, "icon.png", 9)) {
                if (package->icon)
                    return false;
                package->icon = body;
                package->icon_size = length;
            }
        }
        size_t padded = (length + BLOCK - 1) & ~(size_t)(BLOCK - 1);
        if (padded > size - at)
            return false;
        at += padded;
    }
    char format_text[8];
    char hash[65];
    if (!manifest || !parse_info(manifest, manifest_size, &package->info, format_text, hash))
        return false;
    if (strcmp(format_text, "1")) {
        *error = "This app needs a newer version of flint.";
        return false;
    }
    char actual[65];
    if (!package->program)
        return false;
    hash_text(package, actual);
    if (strcmp(hash, actual))
        return false;
    if (!(package->script ? valid_script : valid_program)(package->program, package->program_size)) {
        *error = "The program in this .fli was not made for flint.";
        return false;
    }
    if (package->icon && (package->icon_size < 8 || memcmp(package->icon, "\x89PNG\r\n\x1a\n", 8)))
        return false;
    *error = 0;
    return true;
}

static size_t add_entry(uint8_t *out, size_t at, const char *name, const void *data, size_t size)
{
    uint8_t *header = out + at;
    size_t padded = (size + BLOCK - 1) & ~(size_t)(BLOCK - 1);
    memset(header, 0, BLOCK);
    memcpy(header, name, strlen(name));
    memcpy(header + 100, "0000644", 8);
    memcpy(header + 108, "0000000", 8);
    memcpy(header + 116, "0000000", 8);
    memcpy(header + 136, "00000000000", 12);
    for (int i = 0; i < 11; i++)
        header[124 + i] = (uint8_t)('0' + ((size >> (3 * (10 - i))) & 7));
    header[156] = '0';
    memcpy(header + 257, "ustar\00000", 8);
    size_t sum = 8 * ' ';
    for (int i = 0; i < BLOCK; i++)
        sum += header[i];
    for (int i = 0; i < 6; i++)
        header[148 + i] = (uint8_t)('0' + ((sum >> (3 * (5 - i))) & 7));
    header[155] = ' ';
    memcpy(header + BLOCK, data, size);
    memset(header + BLOCK + size, 0, padded - size);
    return at + BLOCK + padded;
}

size_t fli_build(const struct fli_info *info, const void *script, size_t script_size, const void *icon, size_t icon_size,
                 uint8_t *out, size_t size)
{
    struct fli_package package = { .program = script, .program_size = script_size, .icon = icon, .icon_size = icon_size };
    char hash[65];
    char manifest[FLI_INFO_MAX];
    if (size < FLI_OVERHEAD || script_size > size - FLI_OVERHEAD || icon_size > size - FLI_OVERHEAD - script_size)
        return 0;
    hash_text(&package, hash);
    int length = format(manifest, sizeof(manifest),
                        "format = 1\nname = %s\ntitle = %s\nversion = %s\nauthor = %s\nabout = %s\nsha256 = %s\n",
                        info->name, info->title, info->version, info->author, info->about, hash);
    size_t at = add_entry(out, 0, "app.txt", manifest, (size_t)length);
    at = add_entry(out, at, "main.js", script, script_size);
    if (icon_size)
        at = add_entry(out, at, "icon.png", icon, icon_size);
    memset(out + at, 0, BLOCK * 2);
    at += BLOCK * 2;
    const char *error;
    return fli_parse(out, at, &package, &error) ? at : 0;
}

/* The details go after the program in the installed .app. The kernel ignores them. */
size_t fli_footer_write(const struct fli_info *info, uint8_t *out, size_t size)
{
    int length = format((char *)out, size, "name = %s\ntitle = %s\nversion = %s\nauthor = %s\nabout = %s\n", info->name,
                        info->title, info->version, info->author, info->about);
    if (length < 0 || (size_t)length + FOOTER_SIZE > size)
        return 0;
    uint32_t stored = (uint32_t)length;
    memcpy(out + length, &stored, 4);
    memcpy(out + length + 4, FOOTER_MAGIC, 8);
    return (size_t)length + FOOTER_SIZE;
}

size_t fli_footer_size(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint32_t length;
    if (size < FOOTER_SIZE || memcmp(bytes + size - 8, FOOTER_MAGIC, 8))
        return 0;
    memcpy(&length, bytes + size - FOOTER_SIZE, 4);
    return length <= FLI_INFO_MAX && length <= size - FOOTER_SIZE ? length + FOOTER_SIZE : 0;
}

bool fli_footer_read(const void *data, size_t size, struct fli_info *info)
{
    const uint8_t *bytes = data;
    size_t footer = fli_footer_size(data, size);
    char format_text[8];
    char hash[65];
    return footer && parse_info((const char *)bytes + size - footer, footer - FOOTER_SIZE, info, format_text, hash);
}
