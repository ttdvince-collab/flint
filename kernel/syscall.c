#include "kernel.h"

#define MAX_ALLOC (64ULL * 1024 * 1024)

static bool reschedule[MAX_CPUS];

static bool user_range(uint64_t address, size_t length)
{
    if (address + length < address || address + length > USER_TOP)
        return false;
    uint64_t space = proc_current()->space;
    for (uint64_t page = address & ~0xfffULL; page < address + length; page += PAGE_SIZE)
        if (!vmm_translate(space, page))
            return false;
    return true;
}

static bool user_string(uint64_t address, char *out, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        if (!user_range(address + i, 1))
            return false;
        out[i] = ((const char *)address)[i];
        if (!out[i])
            return true;
    }
    return false;
}

static struct open_file *file_for(int fd)
{
    if (fd < 3 || fd >= MAX_FILES)
        return 0;
    struct open_file *file = &proc_current()->files[fd];
    return file->node ? file : 0;
}

static bool close_slot(struct open_file *file)
{
    struct file_node *node = file->node;
    bool saved = true;
    file->node = 0;
    if (node->dirty && fat_owns(node->name) && !proc_file_in_use(node)) {
        saved = fat_save(fat_name(node->name), node->data, node->size);
        if (!saved)
            kprintf("disk: could not save %s\n", node->name);
        node->dirty = false;
    }
    return saved;
}

static int64_t sys_write(int fd, uint64_t buffer, size_t length)
{
    if (!user_range(buffer, length))
        return -1;
    if (fd == 1 || fd == 2) {
        console_write((const char *)buffer, length);
        return (int64_t)length;
    }
    struct open_file *file = file_for(fd);
    if (!file || !perm_can_write(file->node, proc_current()->euid))
        return -1;
    size_t written = fs_write(file->node, file->offset, (const void *)buffer, length);
    file->offset += written;
    return (int64_t)written;
}

static int64_t sys_exit(int code)
{
    struct process *process = proc_current();
    for (int fd = 3; fd < MAX_FILES; fd++)
        if (process->files[fd].node)
            close_slot(&process->files[fd]);
    proc_exit(code);
    reschedule[cpu_index()] = true;
    return 0;
}

static int64_t sys_read(int fd, uint64_t buffer, size_t length)
{
    struct open_file *file = file_for(fd);
    if (!file || !user_range(buffer, length))
        return -1;
    size_t count = fs_read(file->node, file->offset, (void *)buffer, length);
    file->offset += count;
    return (int64_t)count;
}

static bool printable_name(const char *path)
{
    for (const char *c = path; *c; c++)
        if ((unsigned char)*c < 32 || *c == 127)
            return false;
    return true;
}

static int64_t sys_open(uint64_t path_address, int flags)
{
    char path[FLINT_NAME_MAX];
    if (!user_string(path_address, path, sizeof(path)))
        return -1;
    struct process *process = proc_current();
    int fd = 3;
    while (fd < MAX_FILES && process->files[fd].node)
        fd++;
    if (fd == MAX_FILES)
        return -1;
    uint32_t user = process->euid;
    struct file_node *existing = fs_find(path);
    if (flags & FLINT_O_CREATE) {
        if (existing ? !perm_can_write(existing, user) : !printable_name(path) || !perm_can_create(path, user))
            return -1;
    } else if (!existing || !perm_can_read(existing, user)) {
        return -1;
    }
    struct file_node *node = (flags & FLINT_O_CREATE) ? fs_create(path) : existing;
    if (!node)
        return -1;
    if (!existing) {
        node->owner = user;
        node->mode = FLINT_MODE_PRIVATE;
        if (fat_owns(path))
            perm_save();
    }
    if (flags & FLINT_O_CREATE)
        fs_truncate(node);
    process->files[fd] = (struct open_file){ node, 0 };
    return fd;
}

static int64_t sys_close(int fd)
{
    struct open_file *file = file_for(fd);
    if (!file)
        return -1;
    return close_slot(file) ? 0 : -1;
}

static int64_t sys_readdir(int index, uint64_t name, size_t size)
{
    struct file_node *node = fs_entry(index);
    if (!node || !user_range(name, size) || !size)
        return -1;
    str_copy((char *)name, node->name, size);
    return (int64_t)node->size;
}

static int64_t sys_unlink(uint64_t path_address)
{
    char path[FLINT_NAME_MAX];
    if (!user_string(path_address, path, sizeof(path)))
        return -1;
    struct file_node *node = fs_find(path);
    if (!node || proc_file_in_use(node) || !perm_can_write(node, proc_current()->euid) ||
        !perm_can_create(path, proc_current()->euid))
        return -1;
    bool on_disk = fat_owns(path);
    if (on_disk)
        fat_delete(fat_name(path));
    bool removed = fs_unlink(path);
    if (on_disk)
        perm_save();
    return removed ? 0 : -1;
}

static int64_t sys_wifi(int op, uint64_t address, size_t size)
{
    if (size > 4096 || (size && !user_range(address, size)))
        return -1;
    return wifi_call(op, size ? (void *)address : 0, size);
}

static int64_t sys_install(int op, uint64_t address, size_t size)
{
    if (size > 4096 || (size && !user_range(address, size)))
        return -1;
    if (op == INSTALL_RUN && proc_current()->uid != FLINT_ROOT)
        return -1;
    return install_call(op, size ? (void *)address : 0, size);
}

static int64_t sys_user(int op, uint32_t value)
{
    struct process *process = proc_current();
    switch (op) {
    case USER_GET_UID:
        return process->uid;
    case USER_GET_EUID:
        return process->euid;
    case USER_SET_EUID:
        if (process->uid != FLINT_ROOT && value != process->uid)
            return -1;
        process->euid = value;
        return 0;
    case USER_SET_UID:
        if (process->uid != FLINT_ROOT && process->euid != FLINT_ROOT)
            return -1;
        process->uid = value;
        process->euid = value;
        return 0;
    default:
        return -1;
    }
}

static int64_t sys_chmod(uint64_t path_address, uint32_t mode)
{
    char path[FLINT_NAME_MAX];
    if (!user_string(path_address, path, sizeof(path)))
        return -1;
    struct file_node *node = fs_find(path);
    uint32_t user = proc_current()->euid;
    if (!node || (user != FLINT_ROOT && node->owner != user))
        return -1;
    node->mode = mode & FLINT_MODE_PUBLIC;
    if (fat_owns(path))
        perm_save();
    return 0;
}

static int64_t sys_chown(uint64_t path_address, uint32_t owner)
{
    char path[FLINT_NAME_MAX];
    if (!user_string(path_address, path, sizeof(path)))
        return -1;
    struct file_node *node = fs_find(path);
    if (!node || proc_current()->euid != FLINT_ROOT)
        return -1;
    node->owner = owner;
    if (fat_owns(path))
        perm_save();
    return 0;
}

static int64_t sys_stat(uint64_t path_address, uint64_t out)
{
    char path[FLINT_NAME_MAX];
    if (!user_string(path_address, path, sizeof(path)) || !user_range(out, sizeof(struct flint_stat)))
        return -1;
    struct file_node *node = fs_find(path);
    if (!node)
        return -1;
    *(struct flint_stat *)out = (struct flint_stat){ node->size, node->owner, node->mode };
    return 0;
}

static int64_t sys_spawn(uint64_t path_address, uint64_t args_address)
{
    char path[FLINT_NAME_MAX];
    char args[ARGS_MAX];
    if (!user_string(path_address, path, sizeof(path)))
        return -1;
    if (!args_address)
        args[0] = 0;
    else if (!user_string(args_address, args, sizeof(args)))
        return -1;
    return proc_spawn(path, args);
}

static int64_t sys_wait(int pid)
{
    int result = proc_wait(pid);
    reschedule[cpu_index()] = proc_current()->state == PROC_WAITING;
    return result;
}

static int64_t sys_sleep(uint64_t ms)
{
    proc_sleep(ms);
    reschedule[cpu_index()] = true;
    return 0;
}

static int64_t sys_alloc(size_t size)
{
    struct process *process = proc_current();
    size = (size + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);
    if (!size || size > MAX_ALLOC || !vmm_map_fresh(process->space, process->heap_end, size))
        return 0;
    uint64_t address = process->heap_end;
    process->heap_end += size;
    return (int64_t)address;
}

static int64_t sys_fb_info(uint64_t address)
{
    if (!user_range(address, sizeof(struct flint_fb_info)))
        return -1;
    struct surface *screen = fb_surface();
    *(struct flint_fb_info *)address = (struct flint_fb_info){ (uint32_t)screen->width, (uint32_t)screen->height };
    return 0;
}

static int64_t sys_fb_present(uint64_t pixels, int x, int y, int w, int h)
{
    struct surface *screen = fb_surface();
    if (!user_range(pixels, (size_t)screen->width * screen->height * 4))
        return -1;
    int64_t left = x > 0 ? x : 0;
    int64_t top = y > 0 ? y : 0;
    int64_t right = (int64_t)x + w < screen->width ? (int64_t)x + w : screen->width;
    int64_t bottom = (int64_t)y + h < screen->height ? (int64_t)y + h : screen->height;
    if (right <= left || bottom <= top)
        return 0;
    spin_lock(&fb_lock);
    console_detach();
    fb_blit_user((const uint32_t *)pixels, (int)left, (int)top, (int)(right - left), (int)(bottom - top));
    spin_unlock(&fb_lock);
    return 0;
}

static int64_t sys_poll_event(uint64_t address)
{
    if (!user_range(address, sizeof(struct flint_event)))
        return -1;
    return input_poll((struct flint_event *)address);
}

static int64_t sys_console_read(uint64_t buffer, size_t length, uint64_t position)
{
    if (!user_range(buffer, length) || !user_range(position, sizeof(uint64_t)))
        return -1;
    return (int64_t)console_read((char *)buffer, length, (uint64_t *)position);
}

static int64_t sys_proc_list(uint64_t address, int max)
{
    if (max < 0 || !user_range(address, (size_t)max * sizeof(struct flint_proc_info)))
        return -1;
    return proc_list((struct flint_proc_info *)address, max);
}

static int64_t sys_sysinfo(uint64_t address)
{
    if (!user_range(address, sizeof(struct flint_sysinfo)))
        return -1;
    *(struct flint_sysinfo *)address = (struct flint_sysinfo){
        .memory_total = pmm_total_bytes(),
        .memory_used = pmm_used_bytes(),
        .uptime_ms = uptime_ms(),
        .process_count = (uint32_t)proc_count(),
        .file_count = (uint32_t)fs_count(),
        .disk_mounted = fat_owns("disk/"),
        .cpu_count = (uint32_t)cpu_count(),
    };
    return 0;
}

static int64_t sys_net_info(uint64_t address)
{
    if (!user_range(address, sizeof(struct flint_net_info)))
        return -1;
    net_info((struct flint_net_info *)address);
    return 0;
}

static int64_t sys_dns_resolve(uint64_t name_address, uint64_t ip_address)
{
    char name[FLINT_NAME_MAX];
    uint32_t ip = 0;
    if (!user_string(name_address, name, sizeof(name)) || !user_range(ip_address, sizeof(uint32_t)))
        return -1;
    int result = net_resolve(name, &ip);
    *(uint32_t *)ip_address = ip;
    return result;
}

static int64_t sys_tcp_send(int socket, uint64_t buffer, size_t length)
{
    if (!user_range(buffer, length))
        return -1;
    return tcp_send(socket, proc_current()->pid, (const void *)buffer, length);
}

static int64_t sys_tcp_recv(int socket, uint64_t buffer, size_t length)
{
    if (!user_range(buffer, length))
        return -1;
    return tcp_recv(socket, proc_current()->pid, (void *)buffer, length);
}

static int64_t sys_random(uint64_t buffer, size_t length)
{
    if (length > 4096 || !user_range(buffer, length))
        return -1;
    random_fill((uint8_t *)buffer, length);
    return (int64_t)length;
}

static int64_t sys_win_create(uint64_t title_address, int width, int height)
{
    char title[WINDOW_TITLE_MAX];
    if (!user_string(title_address, title, sizeof(title)))
        return -1;
    return window_create(proc_current()->pid, title, width, height);
}

static int64_t sys_win_present(int id, uint64_t pixels)
{
    size_t bytes = window_pixel_bytes(id);
    if (!bytes || !user_range(pixels, bytes))
        return -1;
    return window_present(id, proc_current()->pid, (const uint32_t *)pixels);
}

static int64_t sys_win_poll(int id, uint64_t event)
{
    if (!user_range(event, sizeof(struct flint_event)))
        return -1;
    return window_poll(id, proc_current()->pid, (struct flint_event *)event);
}

static int64_t sys_win_send(int id, uint64_t event)
{
    if (!user_range(event, sizeof(struct flint_event)))
        return -1;
    return window_send(id, (const struct flint_event *)event);
}

static int64_t sys_win_list(uint64_t address, int max)
{
    if (max < 0 || !user_range(address, (size_t)max * sizeof(struct flint_window_info)))
        return -1;
    return window_list((struct flint_window_info *)address, max);
}

static int64_t sys_win_blit(int id, uint64_t dest, int width, int height, uint64_t position)
{
    if (width <= 0 || height <= 0 || !user_range(dest, (size_t)width * height * 4))
        return -1;
    int x = (int)(int32_t)(position & 0xffffffff);
    int y = (int)(int32_t)(position >> 32);
    return window_blit(id, (uint32_t *)dest, width, height, x, y);
}

static int64_t sys_devices(uint64_t address, int max)
{
    if (max < 0 || !user_range(address, (size_t)max * FLINT_DEVICE_NAME))
        return -1;
    return device_list((char (*)[FLINT_DEVICE_NAME])address, max);
}

static int64_t sys_audio(int op, uint64_t buffer, size_t length)
{
    if (op == AUDIO_WRITE) {
        if (!user_range(buffer, length))
            return -1;
        return hda_write((const uint8_t *)buffer, length);
    }
    if (op == AUDIO_PENDING)
        return hda_pending();
    if (op == AUDIO_STOP) {
        hda_stop();
        return 0;
    }
    return -1;
}

static int64_t sys_power(int action, uint64_t address)
{
    if (action == POWER_STATUS) {
        if (!user_range(address, sizeof(struct flint_power_status)))
            return -1;
        aml_status((struct flint_power_status *)address);
        return 0;
    }
    if (action == POWER_SLEEP || action == POWER_WAKE) {
        aml_backlight(action == POWER_WAKE);
        kprintf("power: %s\n", action == POWER_SLEEP ? "going to sleep" : "waking up");
        return 0;
    }
    if (action == POWER_SAFE) {
        if (!fat_owns(SAFE_MODE_NODE) || !fat_save(fat_name(SAFE_MODE_NODE), (const uint8_t *)"1", 1))
            return -1;
        kprintf("flint: rebooting into safe mode\n");
        power_reboot();
    }
    if (action != POWER_OFF && action != POWER_REBOOT)
        return -1;
    kprintf("flint: %s\n", action == POWER_OFF ? "powering off" : "rebooting");
    if (action == POWER_OFF)
        power_off();
    power_reboot();
}

static int64_t invoke(struct interrupt_frame *f)
{
    switch (f->rax) {
    case SYS_EXIT:
        return sys_exit((int)f->rdi);
    case SYS_WRITE:
        return sys_write((int)f->rdi, f->rsi, f->rdx);
    case SYS_READ:
        return sys_read((int)f->rdi, f->rsi, f->rdx);
    case SYS_OPEN:
        return sys_open(f->rdi, (int)f->rsi);
    case SYS_CLOSE:
        return sys_close((int)f->rdi);
    case SYS_READDIR:
        return sys_readdir((int)f->rdi, f->rsi, f->rdx);
    case SYS_UNLINK:
        return sys_unlink(f->rdi);
    case SYS_SPAWN:
        return sys_spawn(f->rdi, f->rsi);
    case SYS_WAIT:
        return sys_wait((int)f->rdi);
    case SYS_YIELD:
        reschedule[cpu_index()] = true;
        return 0;
    case SYS_SLEEP:
        return sys_sleep(f->rdi);
    case SYS_GETPID:
        return proc_current()->pid;
    case SYS_UPTIME:
        return (int64_t)uptime_ms();
    case SYS_ALLOC:
        return sys_alloc(f->rdi);
    case SYS_FB_INFO:
        return sys_fb_info(f->rdi);
    case SYS_FB_PRESENT:
        return sys_fb_present(f->rdi, (int)f->rsi, (int)f->rdx, (int)f->r10, (int)f->r8);
    case SYS_POLL_EVENT:
        return sys_poll_event(f->rdi);
    case SYS_CONSOLE_READ:
        return sys_console_read(f->rdi, f->rsi, f->rdx);
    case SYS_PROC_LIST:
        return sys_proc_list(f->rdi, (int)f->rsi);
    case SYS_SYSINFO:
        return sys_sysinfo(f->rdi);
    case SYS_NET_INFO:
        return sys_net_info(f->rdi);
    case SYS_DNS_RESOLVE:
        return sys_dns_resolve(f->rdi, f->rsi);
    case SYS_TCP_CONNECT:
        return tcp_connect((uint32_t)f->rdi, (uint16_t)f->rsi, proc_current()->pid);
    case SYS_TCP_STATUS:
        return tcp_status((int)f->rdi, proc_current()->pid);
    case SYS_TCP_SEND:
        return sys_tcp_send((int)f->rdi, f->rsi, f->rdx);
    case SYS_TCP_RECV:
        return sys_tcp_recv((int)f->rdi, f->rsi, f->rdx);
    case SYS_TCP_CLOSE:
        return tcp_close((int)f->rdi, proc_current()->pid);
    case SYS_TIME:
        return (int64_t)clock_unix_time();
    case SYS_RANDOM:
        return sys_random(f->rdi, f->rsi);
    case SYS_WIN_CREATE:
        return sys_win_create(f->rdi, (int)f->rsi, (int)f->rdx);
    case SYS_WIN_DESTROY:
        return window_destroy((int)f->rdi, proc_current()->pid);
    case SYS_WIN_PRESENT:
        return sys_win_present((int)f->rdi, f->rsi);
    case SYS_WIN_POLL:
        return sys_win_poll((int)f->rdi, f->rsi);
    case SYS_WIN_SEND:
        return sys_win_send((int)f->rdi, f->rsi);
    case SYS_WIN_LIST:
        return sys_win_list(f->rdi, (int)f->rsi);
    case SYS_WIN_BLIT:
        return sys_win_blit((int)f->rdi, f->rsi, (int)f->rdx, (int)f->r10, f->r8);
    case SYS_DEVICES:
        return sys_devices(f->rdi, (int)f->rsi);
    case SYS_POWER:
        return sys_power((int)f->rdi, f->rsi);
    case SYS_AUDIO:
        return sys_audio((int)f->rdi, f->rsi, f->rdx);
    case SYS_WIFI:
        return sys_wifi((int)f->rdi, f->rsi, f->rdx);
    case SYS_INSTALL:
        return sys_install((int)f->rdi, f->rsi, f->rdx);
    case SYS_USER:
        return sys_user((int)f->rdi, (uint32_t)f->rsi);
    case SYS_CHMOD:
        return sys_chmod(f->rdi, (uint32_t)f->rsi);
    case SYS_CHOWN:
        return sys_chown(f->rdi, (uint32_t)f->rsi);
    case SYS_STAT:
        return sys_stat(f->rdi, f->rsi);
    case SYS_PANIC:
        panic("panic command run from the terminal");
    default:
        return -1;
    }
}

struct interrupt_frame *syscall_dispatch(struct interrupt_frame *frame)
{
    int cpu = cpu_index();
    reschedule[cpu] = false;
    frame->rax = (uint64_t)invoke(frame);
    if (reschedule[cpu])
        return proc_schedule(frame);
    return frame;
}
