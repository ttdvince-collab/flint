#pragma once

#include <flint/abi.h>
#include <flint/common.h>

static inline long syscall5(long number, long a, long b, long c, long d, long e)
{
    long result;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8) : "memory");
    return result;
}

#define syscall0(n) syscall5(n, 0, 0, 0, 0, 0)
#define syscall1(n, a) syscall5(n, (long)(a), 0, 0, 0, 0)
#define syscall2(n, a, b) syscall5(n, (long)(a), (long)(b), 0, 0, 0)
#define syscall3(n, a, b, c) syscall5(n, (long)(a), (long)(b), (long)(c), 0, 0)

__attribute__((noreturn)) void exit(int code);
long write(int fd, const void *buffer, size_t length);
long read(int fd, void *buffer, size_t length);
int open(const char *path, int flags);
int close(int fd);
long readdir(int index, char *name, size_t size);
int unlink(const char *path);
int spawn(const char *path, const char *args);
int split_args(char *line, char **argv, int max);
int wait(int pid);
void yield(void);
void sleep_ms(uint64_t ms);
int getpid(void);
uint64_t uptime_ms(void);
void fb_info(struct flint_fb_info *info);
void fb_present(const uint32_t *pixels, int x, int y, int w, int h);
int poll_event(struct flint_event *event);
size_t console_read(char *buffer, size_t length, uint64_t *position);
int proc_list(struct flint_proc_info *list, int max);
void sysinfo(struct flint_sysinfo *info);
int device_list(char (*names)[FLINT_DEVICE_NAME], int max);
void power(enum flint_power action);
bool power_safe_mode(void);
int power_status(struct flint_power_status *out);
long audio_write(const void *data, size_t length);
void kernel_panic(void);
uint32_t getuid(void);
uint32_t geteuid(void);
int seteuid(uint32_t uid);
int setuid(uint32_t uid);
int chmod(const char *path, uint32_t mode);
int chown(const char *path, uint32_t owner);
int file_stat(const char *path, struct flint_stat *info);
uint32_t become_system(void);
void return_from_system(uint32_t saved);
int wifi_info(struct flint_wifi_info *info);
int wifi_scan(void);
int wifi_start(void);
int install_disks(struct flint_disk *list, int max);
int install_run(struct flint_install *request);
int wifi_networks(struct flint_wifi_network *list, int max);
int wifi_connect(const struct flint_wifi_connect *request);
long audio_pending(void);
void audio_stop(void);
void cpu_name(char *name, size_t size);
bool image_file(const char *name);
bool app_file(const char *name);
bool package_file(const char *name);
int open_file(const char *path);

void net_info(struct flint_net_info *info);
int dns_resolve(const char *name, uint32_t *ip);
int tcp_connect(uint32_t ip, uint16_t port);
int tcp_status(int socket);
long tcp_send(int socket, const void *data, size_t length);
long tcp_recv(int socket, void *buffer, size_t length);
int tcp_close(int socket);
int tcp_open(const char *host, uint16_t port, uint32_t *ip);
bool tcp_send_all(int socket, const void *data, size_t length);
void format_ip(char *text, size_t size, uint32_t ip);

uint64_t unix_time(void);
void random_bytes(void *buffer, size_t length);
int win_create(const char *title, int width, int height);
void win_destroy(int id);
void win_present(int id, const uint32_t *pixels);
int win_poll(int id, struct flint_event *event);
int win_send(int id, const struct flint_event *event);
int win_list(struct flint_window_info *list, int max);
void win_blit(int id, uint32_t *dest, int width, int height, int x, int y);

void *malloc(size_t size);
void free(void *pointer);
void *realloc(void *pointer, size_t size);
int printf(const char *fmt, ...);
void puts(const char *text);
