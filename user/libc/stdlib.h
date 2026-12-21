#pragma once

#include <stddef.h>

void *malloc(size_t size);
void free(void *pointer);
void *realloc(void *pointer, size_t size);
void *calloc(size_t count, size_t size);
size_t malloc_usable_size(void *pointer);
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
long strtol(const char *text, char **end, int base);
long long strtoll(const char *text, char **end, int base);
unsigned long strtoul(const char *text, char **end, int base);
unsigned long long strtoull(const char *text, char **end, int base);
int atoi(const char *text);
__attribute__((noreturn)) void abort(void);
__attribute__((noreturn)) void exit(int code);
char *getenv(const char *name);

#define alloca __builtin_alloca

static inline int abs(int value)
{
    return value < 0 ? -value : value;
}

static inline long labs(long value)
{
    return value < 0 ? -value : value;
}
