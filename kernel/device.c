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

void device_remove(const char *fmt, ...)
{
    char name[FLINT_DEVICE_NAME];
    va_list args;
    va_start(args, fmt);
    vformat(name, sizeof(name), fmt, args);
    va_end(args);
    for (int i = 0; i < count; i++) {
        if (strcmp(names[i], name))
            continue;
        memmove(names[i], names[i + 1], (size_t)(count - i - 1) * FLINT_DEVICE_NAME);
        count--;
        return;
    }
}

int device_list(char (*out)[FLINT_DEVICE_NAME], int max)
{
    int n = count < max ? count : max;
    memcpy(out, names, (size_t)n * FLINT_DEVICE_NAME);
    return n;
}
