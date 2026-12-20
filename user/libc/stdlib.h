#pragma once

#include <stddef.h>

void *malloc(size_t size);
void free(void *pointer);
void *realloc(void *pointer, size_t size);
void *calloc(size_t count, size_t size);
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
long strtol(const char *text, char **end, int base);
long long strtoll(const char *text, char **end, int base);

static inline int abs(int value)
{
    return value < 0 ? -value : value;
}
