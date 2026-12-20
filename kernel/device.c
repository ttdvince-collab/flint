#include "kernel.h"

#define MAX_DEVICES 96

static char names[MAX_DEVICES][FLINT_DEVICE_NAME];
static int count;

void device_add(const char *fmt, ...)
{
    if (count == MAX_DEVICES)
        return;
    va_list args;
    va_start(args, fmt);
    vformat(names[count++], FLINT_DEVICE_NAME, fmt, args);
    va_end(args);
}

void device_remove_prefix(const char *fmt, ...)
{
    char prefix[FLINT_DEVICE_NAME];
    va_list args;
    va_start(args, fmt);
    vformat(prefix, sizeof(prefix), fmt, args);
    va_end(args);
    size_t length = strlen(prefix);
    int kept = 0;
    for (int i = 0; i < count; i++)
        if (strncmp(names[i], prefix, length))
            memmove(names[kept++], names[i], FLINT_DEVICE_NAME);
    count = kept;
}

int device_list(char (*out)[FLINT_DEVICE_NAME], int max)
{
    int n = count < max ? count : max;
    memcpy(out, names, (size_t)n * FLINT_DEVICE_NAME);
    return n;
}
