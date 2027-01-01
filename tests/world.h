#pragma once

/* A small fake flint for testing apps on the build computer: files in memory and scripted input. */

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flint/abi.h>
#include <flint/common.h>

void str_copy(char *dest, const char *src, size_t size) { snprintf(dest, size, "%s", src); }

struct file { char name[64]; uint8_t *data; size_t size; uint32_t owner; } files[16];
static int opened = -1;
static size_t position, disk_limit;
static char spawned[64];
static jmp_buf finished;
static uint64_t now = 1000;
static int window_w, window_h;
static char window_title[64];
void (*world_present)(const uint32_t *pixels, int w, int h);
static struct flint_event events[512];
static int event_count, event_next;

static struct file *find(const char *name)
{
    for (int i = 0; i < 16; i++)
        if (files[i].name[0] && !strcmp(files[i].name, name))
            return &files[i];
    return 0;
}
static struct file *put(const char *name, const void *data, size_t size, uint32_t owner)
{
    struct file *file = find(name);
    for (int i = 0; i < 16 && !file; i++)
        if (!files[i].name[0])
            file = &files[i];
    strcpy(file->name, name);
    file->data = realloc(file->data, size + 1);
    memcpy(file->data, data, size);
    file->size = size;
    file->owner = owner;
    return file;
}
int flint_open(const char *path, int flags)
{
    struct file *file = find(path);
    if (file && file->owner != 1000)
        return -1;
    if (flags & FLINT_O_CREATE)
        file = put(path, "", 0, 1000);
    if (!file)
        return -1;
    opened = (int)(file - files);
    position = 0;
    return 3;
}
long flint_read(int fd, void *out, size_t length)
{
    struct file *file = &files[opened];
    size_t left = file->size - position;
    length = length < left ? length : left;
    memcpy(out, file->data + position, length);
    position += length;
    return (long)length;
}
long flint_write(int fd, const void *data, size_t length)
{
    struct file *file = &files[opened];
    file->data = realloc(file->data, file->size + length + 1);
    memcpy(file->data + file->size, data, length);
    file->size += length;
    return (long)length;
}
int flint_close(int fd) { return disk_limit && files[opened].size > disk_limit ? -1 : 0; }
int flint_unlink(const char *path) { struct file *f = find(path); if (f) f->name[0] = 0; return f ? 0 : -1; }
int flint_spawn(const char *path, const char *args) { strcpy(spawned, path); return 5; }
void flint_exit(int code) { longjmp(finished, 1); }
int flint_puts(const char *text) { return puts(text); }
int file_stat(const char *path, struct flint_stat *info)
{
    struct file *f = find(path);
    if (!f)
        return -1;
    *info = (struct flint_stat){ f->size, f->owner, FLINT_MODE_PRIVATE };
    return 0;
}
void sysinfo(struct flint_sysinfo *info) { memset(info, 0, sizeof(*info)); info->disk_mounted = 1; }
int win_create(const char *title, int w, int h)
{
    str_copy(window_title, title, sizeof(window_title));
    window_w = w;
    window_h = h;
    return 1;
}
void win_destroy(int id) {}
void win_present(int id, const uint32_t *pixels)
{
    if (world_present)
        world_present(pixels, window_w, window_h);
}
void sleep_ms(uint64_t ms) { now += ms; }
uint64_t uptime_ms(void) { return ++now; }
uint32_t geteuid(void) { return 1000; }
void fb_info(struct flint_fb_info *info) { *info = (struct flint_fb_info){ 1280, 800 }; }
long readdir(int index, char *name, size_t size)
{
    for (int i = 0; i < 16; i++)
        if (files[i].name[0] && !index--) {
            str_copy(name, files[i].name, size);
            return (long)files[i].size;
        }
    return -1;
}
int win_poll(int id, struct flint_event *event)
{
    if (event_next == event_count) {
        *event = (struct flint_event){ .type = EVENT_CLOSE };
        return 1;
    }
    *event = events[event_next++];
    return event->type != EVENT_NONE;
}
bool image_file(const char *name) { return false; }
