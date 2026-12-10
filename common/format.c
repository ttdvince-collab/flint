#include <flint/common.h>

struct output {
    char *buffer;
    size_t size;
    size_t length;
};

static void emit(struct output *out, char c)
{
    if (out->length + 1 < out->size)
        out->buffer[out->length] = c;
    out->length++;
}

static void emit_padded(struct output *out, const char *text, int width, char pad, int left)
{
    int length = (int)strlen(text);
    if (!left)
        for (int i = length; i < width; i++)
            emit(out, pad);
    while (*text)
        emit(out, *text++);
    if (left)
        for (int i = length; i < width; i++)
            emit(out, ' ');
}

static void number_to_text(char *text, uint64_t value, int base, int negative)
{
    char digits[24];
    int count = 0;
    do {
        digits[count++] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value);
    if (negative)
        *text++ = '-';
    while (count)
        *text++ = digits[--count];
    *text = 0;
}

int vformat(char *buffer, size_t size, const char *fmt, va_list args)
{
    struct output out = { buffer, size, 0 };
    char text[32];
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            emit(&out, *fmt);
            continue;
        }
        fmt++;
        int left = 0;
        char pad = ' ';
        if (*fmt == '-') {
            left = 1;
            fmt++;
        }
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        int is_long = 0;
        while (*fmt == 'l') {
            is_long = 1;
            fmt++;
        }
        switch (*fmt) {
        case 'd': {
            int64_t value = is_long ? va_arg(args, int64_t) : va_arg(args, int);
            number_to_text(text, value < 0 ? -(uint64_t)value : (uint64_t)value, 10, value < 0);
            emit_padded(&out, text, width, pad, left);
            break;
        }
        case 'u':
        case 'x': {
            uint64_t value = is_long ? va_arg(args, uint64_t) : va_arg(args, unsigned int);
            number_to_text(text, value, *fmt == 'x' ? 16 : 10, 0);
            emit_padded(&out, text, width, pad, left);
            break;
        }
        case 'p':
            emit(&out, '0');
            emit(&out, 'x');
            number_to_text(text, (uint64_t)va_arg(args, void *), 16, 0);
            emit_padded(&out, text, 16, '0', 0);
            break;
        case 's': {
            const char *value = va_arg(args, const char *);
            emit_padded(&out, value ? value : "(null)", width, ' ', left);
            break;
        }
        case 'c':
            emit(&out, (char)va_arg(args, int));
            break;
        case '%':
            emit(&out, '%');
            break;
        default:
            emit(&out, '%');
            if (*fmt)
                emit(&out, *fmt);
            else
                fmt--;
        }
    }
    if (size)
        buffer[out.length < size ? out.length : size - 1] = 0;
    return (int)out.length;
}

int format(char *buffer, size_t size, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int length = vformat(buffer, size, fmt, args);
    va_end(args);
    return length;
}
