#pragma once

#include <flint/common.h>

#define FLI_MAX_SIZE (8u << 20)
#define FLI_SCRIPT_MAX (1u << 20)
#define FLI_INFO_MAX 1024
#define FLI_OVERHEAD 8192

struct fli_info {
    char name[25];
    char title[32];
    char version[16];
    char author[32];
    char about[80];
};

struct fli_package {
    struct fli_info info;
    bool script;
    const uint8_t *program;
    size_t program_size;
    const uint8_t *icon;
    size_t icon_size;
};

bool fli_detect(const void *data, size_t size);
bool fli_parse(const void *data, size_t size, struct fli_package *package, const char **error);
size_t fli_build(const struct fli_info *info, const void *script, size_t script_size, const void *icon, size_t icon_size,
                 uint8_t *out, size_t size);
size_t fli_footer_size(const void *data, size_t size);
size_t fli_footer_write(const struct fli_info *info, uint8_t *out, size_t size);
bool fli_footer_read(const void *data, size_t size, struct fli_info *info);
