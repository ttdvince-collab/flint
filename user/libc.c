#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flint.h"

struct file {
    char *data;
    long size;
    long position;
};

void *calloc(size_t count, size_t size)
{
    if (size && count > (size_t)-1 / size)
        return 0;
    void *memory = malloc(count * size);
    if (memory)
        memset(memory, 0, count * size);
    return memory;
}

char *strchr(const char *text, int c)
{
    for (;; text++) {
        if (*text == (char)c)
            return (char *)text;
        if (!*text)
            return 0;
    }
}

char *strstr(const char *text, const char *needle)
{
    size_t length = strlen(needle);
    for (; *text; text++)
        if (!strncmp(text, needle, length))
            return (char *)text;
    return length ? 0 : (char *)text;
}

char *strncpy(char *dest, const char *src, size_t count)
{
    size_t i = 0;
    for (; i < count && src[i]; i++)
        dest[i] = src[i];
    for (; i < count; i++)
        dest[i] = 0;
    return dest;
}

static void swap_bytes(char *a, char *b, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        char t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

static void sort_range(char *base, long low, long high, size_t size, int (*compare)(const void *, const void *))
{
    while (low < high) {
        char *pivot = base + (size_t)high * size;
        long store = low;
        for (long i = low; i < high; i++) {
            if (compare(base + (size_t)i * size, pivot) < 0) {
                swap_bytes(base + (size_t)i * size, base + (size_t)store * size, size);
                store++;
            }
        }
        swap_bytes(base + (size_t)store * size, pivot, size);
        if (store - low < high - store) {
            sort_range(base, low, store - 1, size, compare);
            low = store + 1;
        } else {
            sort_range(base, store + 1, high, size, compare);
            high = store - 1;
        }
    }
}

void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *))
{
    if (count > 1)
        sort_range(base, 0, (long)count - 1, size, compare);
}

static int digit_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return 99;
}

long long strtoll(const char *text, char **end, int base)
{
    const char *p = text;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
        p++;
    bool negative = *p == '-';
    if (*p == '-' || *p == '+')
        p++;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        base = 16;
    }
    if (base == 0)
        base = *p == '0' ? 8 : 10;
    const char *start = p;
    long long value = 0;
    while (digit_value(*p) < base)
        value = value * base + digit_value(*p++);
    if (end)
        *end = (char *)(p == start ? text : p);
    return negative ? -value : value;
}

long strtol(const char *text, char **end, int base)
{
    return (long)strtoll(text, end, base);
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool scan_number(const char **text, const char *fmt, int width, unsigned *out)
{
    int base = *fmt == 'x' ? 16 : 10;
    const char *p = *text;
    if (*fmt != 'x')
        while (is_space(*p))
            p++;
    bool negative = *fmt == 'd' && *p == '-';
    p += negative;
    unsigned value = 0;
    int used = 0;
    while ((!width || used < width) && digit_value(*p) < base) {
        value = value * (unsigned)base + (unsigned)digit_value(*p++);
        used++;
    }
    if (!used)
        return false;
    *out = negative ? (unsigned)-(int)value : value;
    *text = p;
    return true;
}

int sscanf(const char *text, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int matched = 0;
    while (*fmt) {
        if (is_space(*fmt)) {
            while (is_space(*text))
                text++;
            fmt++;
            continue;
        }
        if (*fmt != '%') {
            if (*text != *fmt)
                break;
            text++;
            fmt++;
            continue;
        }
        fmt++;
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        unsigned value;
        if ((*fmt != 'd' && *fmt != 'u' && *fmt != 'x') || !scan_number(&text, fmt, width, &value))
            break;
        *va_arg(args, unsigned *) = value;
        matched++;
        fmt++;
    }
    va_end(args);
    return matched;
}

FILE *fopen(const char *path, const char *mode)
{
    if (mode[0] != 'r')
        return 0;
    int fd = open(path, 0);
    if (fd < 0)
        return 0;
    FILE *file = malloc(sizeof(FILE));
    if (file)
        *file = (FILE){ 0, 0, 0 };
    char chunk[4096];
    long count;
    while (file && (count = read(fd, chunk, sizeof(chunk))) > 0) {
        char *grown = realloc(file->data, (size_t)(file->size + count));
        if (!grown) {
            free(file->data);
            free(file);
            file = 0;
            break;
        }
        memcpy(grown + file->size, chunk, (size_t)count);
        file->data = grown;
        file->size += count;
    }
    close(fd);
    return file;
}

size_t fread(void *buffer, size_t size, size_t count, FILE *file)
{
    long wanted = (long)(size * count);
    long left = file->size - file->position;
    long got = wanted < left ? wanted : left;
    memcpy(buffer, file->data + file->position, (size_t)got);
    file->position += got;
    return size ? (size_t)got / size : 0;
}

int fseek(FILE *file, long offset, int whence)
{
    long target = whence == SEEK_END ? file->size + offset : whence == SEEK_CUR ? file->position + offset : offset;
    if (target < 0 || target > file->size)
        return -1;
    file->position = target;
    return 0;
}

long ftell(FILE *file)
{
    return file->position;
}

int fclose(FILE *file)
{
    free(file->data);
    free(file);
    return 0;
}
