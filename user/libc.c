#include <errno.h>
#include <fenv.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "flint.h"

struct file {
    char *data;
    long size;
    long position;
    int fd;
};

static struct file standard_in = { 0, 0, 0, 0 };
static struct file standard_out = { 0, 0, 0, 1 };
static struct file standard_error = { 0, 0, 0, 2 };
FILE *stdin = &standard_in;
FILE *stdout = &standard_out;
FILE *stderr = &standard_error;
int errno;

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
        *file = (FILE){ 0, 0, 0, -1 };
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

size_t fwrite(const void *buffer, size_t size, size_t count, FILE *file)
{
    if (!file || file->fd < 1)
        return 0;
    write(file->fd, buffer, size * count);
    return count;
}

int fflush(FILE *file)
{
    (void)file;
    return 0;
}

int fputc(int c, FILE *file)
{
    char byte = (char)c;
    return fwrite(&byte, 1, 1, file) ? c : EOF;
}

int fputs(const char *text, FILE *file)
{
    return fwrite(text, 1, strlen(text), file) ? 0 : EOF;
}

int putchar(int c)
{
    return fputc(c, stdout);
}

struct sink {
    char *buffer;
    size_t size;
    size_t length;
};

static void sink_char(struct sink *out, char c)
{
    if (out->length + 1 < out->size)
        out->buffer[out->length] = c;
    out->length++;
}

static void sink_repeat(struct sink *out, char c, int count)
{
    while (count-- > 0)
        sink_char(out, c);
}

static int digits_of(char *text, unsigned long long value, int base, bool upper)
{
    const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char reverse[32];
    int count = 0;
    do {
        reverse[count++] = set[value % (unsigned)base];
        value /= (unsigned)base;
    } while (value);
    for (int i = 0; i < count; i++)
        text[i] = reverse[count - 1 - i];
    return count;
}

static int fixed_text(char *text, double value, int precision)
{
    int length = 0;
    if (precision > 17)
        precision = 17;
    double scale = 1;
    for (int i = 0; i < precision; i++)
        scale *= 10;
    double rounded = value * scale + 0.5;
    if (rounded >= 1.8e19) {
        length += digits_of(text, (unsigned long long)(value / 1e18), 10, false);
        for (int i = 0; i < 18; i++)
            text[length++] = '0';
        return length;
    }
    unsigned long long whole = (unsigned long long)rounded;
    unsigned long long integer = whole;
    unsigned long long fraction = 0;
    if (precision) {
        unsigned long long divisor = (unsigned long long)scale;
        integer = whole / divisor;
        fraction = whole % divisor;
    }
    length += digits_of(text, integer, 10, false);
    if (precision) {
        text[length++] = '.';
        char part[32];
        int count = digits_of(part, fraction, 10, false);
        for (int i = count; i < precision; i++)
            text[length++] = '0';
        memcpy(text + length, part, (size_t)count);
        length += count;
    }
    return length;
}

static int exponent_text(char *text, double value, int precision, bool upper)
{
    int exponent = 0;
    if (value != 0) {
        while (value >= 10) {
            value /= 10;
            exponent++;
        }
        while (value < 1) {
            value *= 10;
            exponent--;
        }
    }
    int length = fixed_text(text, value, precision);
    if (text[0] == '1' && text[1] == '0' && (length == 2 || text[2] == '.')) {
        value /= 10;
        exponent++;
        length = fixed_text(text, value, precision);
    }
    text[length++] = upper ? 'E' : 'e';
    text[length++] = exponent < 0 ? '-' : '+';
    if (exponent < 0)
        exponent = -exponent;
    if (exponent < 10)
        text[length++] = '0';
    length += digits_of(text + length, (unsigned long long)exponent, 10, false);
    return length;
}

static int float_text(char *text, double value, char kind, int precision, bool alternate)
{
    if (__builtin_isnan(value))
        return (int)(memcpy(text, "nan", 3), 3);
    if (__builtin_isinf(value))
        return (int)(memcpy(text, "inf", 3), 3);
    if (precision < 0)
        precision = 6;
    if (kind == 'f' || kind == 'F')
        return fixed_text(text, value, precision);
    if (kind == 'e' || kind == 'E')
        return exponent_text(text, value, precision, kind == 'E');
    if (precision == 0)
        precision = 1;
    int exponent = 0;
    for (double probe = value; probe >= 10 && exponent < 400; probe /= 10)
        exponent++;
    for (double probe = value; probe != 0 && probe < 1 && exponent > -400; probe *= 10)
        exponent--;
    int length = exponent < -4 || exponent >= precision
                     ? exponent_text(text, value, precision - 1, kind == 'G')
                     : fixed_text(text, value, precision - 1 - exponent);
    if (!alternate) {
        char *mark = memchr(text, '.', (size_t)length);
        if (mark) {
            char *exp = memchr(text, kind == 'G' ? 'E' : 'e', (size_t)length);
            int end = exp ? (int)(exp - text) : length;
            int cut = end;
            while (cut > 0 && text[cut - 1] == '0')
                cut--;
            if (cut > 0 && text[cut - 1] == '.')
                cut--;
            memmove(text + cut, text + end, (size_t)(length - end));
            length -= end - cut;
        }
    }
    return length;
}

int vsnprintf(char *buffer, size_t size, const char *fmt, va_list args)
{
    struct sink out = { buffer, size, 0 };
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            sink_char(&out, *p);
            continue;
        }
        p++;
        bool left = false, zero = false, plus = false, space = false, alternate = false;
        for (;; p++) {
            if (*p == '-')
                left = true;
            else if (*p == '0')
                zero = true;
            else if (*p == '+')
                plus = true;
            else if (*p == ' ')
                space = true;
            else if (*p == '#')
                alternate = true;
            else
                break;
        }
        int width = 0;
        if (*p == '*') {
            width = va_arg(args, int);
            if (width < 0) {
                left = true;
                width = -width;
            }
            p++;
        } else {
            while (*p >= '0' && *p <= '9')
                width = width * 10 + (*p++ - '0');
        }
        int precision = -1;
        if (*p == '.') {
            p++;
            precision = 0;
            if (*p == '*') {
                precision = va_arg(args, int);
                p++;
            } else {
                while (*p >= '0' && *p <= '9')
                    precision = precision * 10 + (*p++ - '0');
            }
        }
        int longs = 0;
        bool size_type = false;
        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'j' || *p == 't' || *p == 'L' || *p == 'q') {
            if (*p == 'l' || *p == 'q' || *p == 'L')
                longs++;
            if (*p == 'z' || *p == 'j' || *p == 't')
                size_type = true;
            p++;
        }
        char text[512];
        int length = 0;
        const char *body = text;
        char sign = 0;
        char kind = *p;
        switch (kind) {
        case 'd':
        case 'i': {
            long long value = longs >= 2 || size_type ? va_arg(args, long long)
                              : longs ? va_arg(args, long) : va_arg(args, int);
            unsigned long long magnitude = value < 0 ? 0ULL - (unsigned long long)value : (unsigned long long)value;
            sign = value < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
            length = digits_of(text, magnitude, 10, false);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            unsigned long long value = longs >= 2 || size_type ? va_arg(args, unsigned long long)
                                       : longs ? va_arg(args, unsigned long) : va_arg(args, unsigned);
            int base = kind == 'u' ? 10 : kind == 'o' ? 8 : 16;
            length = digits_of(text, value, base, kind == 'X');
            break;
        }
        case 'p': {
            uintptr_t value = (uintptr_t)va_arg(args, void *);
            text[0] = '0';
            text[1] = 'x';
            length = 2 + digits_of(text + 2, value, 16, false);
            break;
        }
        case 'c':
            text[0] = (char)va_arg(args, int);
            length = 1;
            break;
        case 's': {
            const char *value = va_arg(args, const char *);
            if (!value)
                value = "(null)";
            body = value;
            length = precision >= 0 ? (int)strnlen(value, (size_t)precision) : (int)strlen(value);
            precision = -1;
            break;
        }
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G': {
            double value = va_arg(args, double);
            sign = __builtin_signbit(value) ? '-' : plus ? '+' : space ? ' ' : 0;
            length = float_text(text, value < 0 ? -value : value, kind, precision, alternate);
            precision = -1;
            break;
        }
        case '%':
            text[0] = '%';
            length = 1;
            break;
        default:
            if (!*p)
                p--;
            continue;
        }
        if (precision >= 0 && kind != 'c' && kind != '%') {
            int pad = precision - length;
            if (pad > 0) {
                memmove(text + pad, text, (size_t)length);
                memset(text, '0', (size_t)pad);
                length += pad;
            }
            zero = false;
        }
        int total = length + (sign ? 1 : 0);
        if (!left && !zero)
            sink_repeat(&out, ' ', width - total);
        if (sign)
            sink_char(&out, sign);
        if (!left && zero)
            sink_repeat(&out, '0', width - total);
        for (int i = 0; i < length; i++)
            sink_char(&out, body[i]);
        if (left)
            sink_repeat(&out, ' ', width - total);
    }
    if (size)
        buffer[out.length < size ? out.length : size - 1] = 0;
    return (int)out.length;
}

int snprintf(char *buffer, size_t size, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vsnprintf(buffer, size, fmt, args);
    va_end(args);
    return length;
}

int sprintf(char *buffer, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vsnprintf(buffer, (size_t)1 << 30, fmt, args);
    va_end(args);
    return length;
}

int vfprintf(FILE *file, const char *fmt, va_list args)
{
    char small[512];
    va_list copy;
    va_copy(copy, args);
    int length = vsnprintf(small, sizeof(small), fmt, copy);
    va_end(copy);
    if (length < (int)sizeof(small)) {
        fwrite(small, 1, (size_t)length, file);
        return length;
    }
    char *big = malloc((size_t)length + 1);
    if (!big)
        return -1;
    vsnprintf(big, (size_t)length + 1, fmt, args);
    fwrite(big, 1, (size_t)length, file);
    free(big);
    return length;
}

int fprintf(FILE *file, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vfprintf(file, fmt, args);
    va_end(args);
    return length;
}

void *memchr(const void *src, int c, size_t count)
{
    const unsigned char *bytes = src;
    for (size_t i = 0; i < count; i++)
        if (bytes[i] == (unsigned char)c)
            return (void *)(bytes + i);
    return 0;
}

size_t strnlen(const char *text, size_t max)
{
    size_t length = 0;
    while (length < max && text[length])
        length++;
    return length;
}

char *strrchr(const char *text, int c)
{
    const char *found = 0;
    for (;; text++) {
        if (*text == (char)c)
            found = text;
        if (!*text)
            return (char *)found;
    }
}

char *strcpy(char *dest, const char *src)
{
    memcpy(dest, src, strlen(src) + 1);
    return dest;
}

char *strcat(char *dest, const char *src)
{
    strcpy(dest + strlen(dest), src);
    return dest;
}

char *strdup(const char *text)
{
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy)
        memcpy(copy, text, length);
    return copy;
}

unsigned long long strtoull(const char *text, char **end, int base)
{
    return (unsigned long long)strtoll(text, end, base);
}

unsigned long strtoul(const char *text, char **end, int base)
{
    return (unsigned long)strtoll(text, end, base);
}

int atoi(const char *text)
{
    return (int)strtol(text, 0, 10);
}

void abort(void)
{
    fputs("abort\n", stderr);
    exit(134);
}

char *getenv(const char *name)
{
    (void)name;
    return 0;
}

int fesetround(int mode)
{
    return mode == 0 ? 0 : -1;
}

int fegetround(void)
{
    return 0;
}

__attribute__((naked, returns_twice)) int setjmp(jmp_buf env)
{
    __asm__ volatile("mov %rbx, 0(%rdi)\n"
                     "mov %rbp, 8(%rdi)\n"
                     "mov %r12, 16(%rdi)\n"
                     "mov %r13, 24(%rdi)\n"
                     "mov %r14, 32(%rdi)\n"
                     "mov %r15, 40(%rdi)\n"
                     "lea 8(%rsp), %rdx\n"
                     "mov %rdx, 48(%rdi)\n"
                     "mov (%rsp), %rdx\n"
                     "mov %rdx, 56(%rdi)\n"
                     "xor %eax, %eax\n"
                     "ret\n");
}

__attribute__((naked, noreturn)) void longjmp(jmp_buf env, int value)
{
    __asm__ volatile("mov %esi, %eax\n"
                     "test %eax, %eax\n"
                     "jnz 1f\n"
                     "inc %eax\n"
                     "1:\n"
                     "mov 0(%rdi), %rbx\n"
                     "mov 8(%rdi), %rbp\n"
                     "mov 16(%rdi), %r12\n"
                     "mov 24(%rdi), %r13\n"
                     "mov 32(%rdi), %r14\n"
                     "mov 40(%rdi), %r15\n"
                     "mov 48(%rdi), %rsp\n"
                     "jmp *56(%rdi)\n");
}

static bool leap_year(long year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static const int month_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

struct tm *gmtime_r(const time_t *t, struct tm *out)
{
    long seconds = *t;
    long days = seconds / 86400;
    long rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        days--;
    }
    out->tm_hour = (int)(rest / 3600);
    out->tm_min = (int)(rest / 60 % 60);
    out->tm_sec = (int)(rest % 60);
    out->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    long year = 1970;
    while (days < 0) {
        year--;
        days += leap_year(year) ? 366 : 365;
    }
    while (days >= (leap_year(year) ? 366 : 365)) {
        days -= leap_year(year) ? 366 : 365;
        year++;
    }
    out->tm_year = (int)(year - 1900);
    out->tm_yday = (int)days;
    int month = 0;
    while (month < 11) {
        int length = month_days[month] + (month == 1 && leap_year(year));
        if (days < length)
            break;
        days -= length;
        month++;
    }
    out->tm_mon = month;
    out->tm_mday = (int)days + 1;
    out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    out->tm_zone = "UTC";
    return out;
}

struct tm *localtime_r(const time_t *t, struct tm *out)
{
    return gmtime_r(t, out);
}

struct tm *gmtime(const time_t *t)
{
    static struct tm result;
    return gmtime_r(t, &result);
}

struct tm *localtime(const time_t *t)
{
    return gmtime(t);
}

time_t mktime(struct tm *tm)
{
    long year = tm->tm_year + 1900L;
    long days = 0;
    for (long y = 1970; y < year; y++)
        days += leap_year(y) ? 366 : 365;
    for (long y = year; y < 1970; y++)
        days -= leap_year(y) ? 366 : 365;
    for (int m = 0; m < tm->tm_mon && m < 12; m++)
        days += month_days[m] + (m == 1 && leap_year(year));
    days += tm->tm_mday - 1;
    return days * 86400 + tm->tm_hour * 3600L + tm->tm_min * 60L + tm->tm_sec;
}

time_t time(time_t *out)
{
    time_t now = (time_t)unix_time();
    if (out)
        *out = now;
    return now;
}

clock_t clock(void)
{
    return (clock_t)uptime_ms();
}

int clock_gettime(int clock_id, struct timespec *ts)
{
    uint64_t ms = uptime_ms();
    if (clock_id == CLOCK_REALTIME) {
        ts->tv_sec = (long)unix_time();
        ts->tv_nsec = (long)(ms % 1000) * 1000000;
    } else {
        ts->tv_sec = (long)(ms / 1000);
        ts->tv_nsec = (long)(ms % 1000) * 1000000;
    }
    return 0;
}

int gettimeofday(struct timeval *tv, void *zone)
{
    (void)zone;
    tv->tv_sec = (long)unix_time();
    tv->tv_usec = (long)(uptime_ms() % 1000) * 1000;
    return 0;
}

static int leading_zeros_128(unsigned __int128 value)
{
    uint64_t high = (uint64_t)(value >> 64);
    if (high)
        return __builtin_clzll(high);
    uint64_t low = (uint64_t)value;
    return low ? 64 + __builtin_clzll(low) : 128;
}

unsigned __int128 __udivmodti4(unsigned __int128 a, unsigned __int128 b, unsigned __int128 *remainder)
{
    unsigned __int128 quotient = 0;
    if (b == 0 || b > a) {
        if (remainder)
            *remainder = b ? a : 0;
        return 0;
    }
    if ((a >> 64) == 0) {
        if (remainder)
            *remainder = (uint64_t)a % (uint64_t)b;
        return (uint64_t)a / (uint64_t)b;
    }
    int shift = leading_zeros_128(b) - leading_zeros_128(a);
    unsigned __int128 divisor = b << shift;
    for (int i = shift; i >= 0; i--) {
        if (a >= divisor) {
            a -= divisor;
            quotient |= (unsigned __int128)1 << i;
        }
        divisor >>= 1;
    }
    if (remainder)
        *remainder = a;
    return quotient;
}

unsigned __int128 __udivti3(unsigned __int128 a, unsigned __int128 b)
{
    return __udivmodti4(a, b, 0);
}

unsigned __int128 __umodti3(unsigned __int128 a, unsigned __int128 b)
{
    unsigned __int128 remainder;
    __udivmodti4(a, b, &remainder);
    return remainder;
}
