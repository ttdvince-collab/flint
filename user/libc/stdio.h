#pragma once

#include <stdarg.h>
#include <stddef.h>

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define EOF (-1)

typedef struct file FILE;

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

FILE *fopen(const char *path, const char *mode);
size_t fread(void *buffer, size_t size, size_t count, FILE *file);
size_t fwrite(const void *buffer, size_t size, size_t count, FILE *file);
int fseek(FILE *file, long offset, int whence);
long ftell(FILE *file);
int fclose(FILE *file);
int fflush(FILE *file);
int fputc(int c, FILE *file);
int fputs(const char *text, FILE *file);
int putchar(int c);
int sscanf(const char *text, const char *fmt, ...);
int printf(const char *fmt, ...);
int fprintf(FILE *file, const char *fmt, ...);
int vfprintf(FILE *file, const char *fmt, va_list args);
int snprintf(char *buffer, size_t size, const char *fmt, ...);
int vsnprintf(char *buffer, size_t size, const char *fmt, va_list args);
int sprintf(char *buffer, const char *fmt, ...);

#define putc fputc
