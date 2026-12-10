#pragma once

#include <stddef.h>

void *malloc(size_t size);
void free(void *pointer);
void *realloc(void *pointer, size_t size);

static inline int abs(int value)
{
    return value < 0 ? -value : value;
}
