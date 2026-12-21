#include <limine.h>

#include "kernel.h"

__attribute__((used, section(".limine_requests_start"))) static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests"))) static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests"))) static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST,
    .revision = 0,
};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_kernel_file_request kernel_file_request = {
    .id = LIMINE_KERNEL_FILE_REQUEST,
    .revision = 0,
};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_module_request module_request = {
    .id = LIMINE_MODULE_REQUEST,
    .revision = 0,
};

__attribute__((used, section(".limine_requests_end"))) static volatile LIMINE_REQUESTS_END_MARKER;

#define SPLASH_BACKGROUND 0xffffff
#define HEAP_BYTES (112 * 1024 * 1024)

static int draw_splash(void)
{
    struct surface *screen = fb_surface();
    const struct flint_image *logo = &flint_logo_large;
    int logo_y = screen->height / 2 - logo->height / 2 - 120;
    if (logo_y < 16)
        logo_y = 16;
    gfx_fill(screen, 0, 0, screen->width, screen->height, SPLASH_BACKGROUND);
    gfx_image(screen, (screen->width - logo->width) / 2, logo_y, logo);
    int title_y = logo_y + logo->height + 12;
    gfx_text(screen, (screen->width - 5 * FONT_WIDTH * 3) / 2, title_y, "flint", 0x111111, 3);
    const struct flint_color_image *mark = &vinbid_mark;
    int mark_width = mark->width + 10 + 9 * FONT_WIDTH;
    int mark_x = (screen->width - mark_width) / 2;
    int mark_y = screen->height - mark->height - 24;
    gfx_color_image(screen, mark_x, mark_y, mark);
    gfx_text(screen, mark_x + mark->width + 10, mark_y + (mark->height - FONT_HEIGHT) / 2, "by vinbid", 0x0b5296, 1);
    return title_y + FONT_HEIGHT * 3 + 20;
}

static void init_framebuffer(void)
{
    struct limine_framebuffer_response *response = framebuffer_request.response;
    if (!response || response->framebuffer_count < 1)
        panic("no framebuffer");
    struct limine_framebuffer *fb = response->framebuffers[0];
    if (fb->bpp != 32)
        panic("framebuffer is %u bpp, need 32", fb->bpp);
    fb_init(fb->address, fb->width, fb->height, fb->pitch);
    console_init(draw_splash());
    kprintf("flint %s booting, framebuffer %ux%u\n", FLINT_VERSION, (unsigned)fb->width, (unsigned)fb->height);
}

static void disable_smap(void)
{
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 &= ~(1ULL << 21);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
}

const void *boot_initrd;
size_t boot_initrd_size;
const void *boot_kernel;
size_t boot_kernel_size;

static void init_filesystem(void)
{
    struct limine_module_response *response = module_request.response;
    if (!response || response->module_count < 1)
        panic("initrd module missing");
    struct limine_file *initrd = response->modules[0];
    boot_initrd = initrd->address;
    boot_initrd_size = initrd->size;
    if (kernel_file_request.response && kernel_file_request.response->kernel_file) {
        boot_kernel = kernel_file_request.response->kernel_file->address;
        boot_kernel_size = kernel_file_request.response->kernel_file->size;
    }
    fs_init(initrd->address, initrd->size);
    kprintf("fs: %d files loaded from initrd (%u KiB)\n", fs_count(), (unsigned)(initrd->size / 1024));
}

void kmain(void)
{
    serial_init();
    if (!LIMINE_BASE_REVISION_SUPPORTED)
        panic("limine base revision 3 not supported");
    init_framebuffer();
    disable_smap();
    gdt_init();
    fpu_init();
    idt_init();
    pic_init();
    pit_init(TIMER_HZ);
    clock_init();
    kprintf("cpu: gdt, tss, idt, pic and %u hz timer ready, rdrand %s\n", TIMER_HZ,
            clock_has_rdrand() ? "available" : "missing, using interrupt timing");
    pmm_init();
    heap_init(HEAP_BYTES);
    vmm_init();
    kprintf("memory: %u MiB usable, %u MiB used after %u MiB heap\n", (unsigned)(pmm_total_bytes() >> 20),
            (unsigned)(pmm_used_bytes() >> 20), HEAP_BYTES >> 20);
    acpi_init();
    pci_init();
    input_init();
    usb_init();
    init_filesystem();
    ahci_init();
    nvme_init();
    storage_init();
    update_apply();
    perm_load();
    bool safe = false;
    if (kernel_file_request.response && kernel_file_request.response->kernel_file &&
        kernel_file_request.response->kernel_file->cmdline) {
        const char *cmdline = kernel_file_request.response->kernel_file->cmdline;
        for (const char *c = cmdline; *c; c++)
            if (!strncmp(c, "safe", 4))
                safe = true;
    }
    if (fs_find(SAFE_MODE_NODE)) {
        safe = true;
        fs_unlink(SAFE_MODE_NODE);
        if (fat_owns(SAFE_MODE_NODE) && !fat_delete(fat_name(SAFE_MODE_NODE)))
            kprintf("boot: could not clear the safe mode request\n");
    }
    if (fs_find(BOOT_MARK_NODE)) {
        safe = true;
        kprintf("boot: the last start did not finish, using safe mode once\n");
    } else if (fat_owns(BOOT_MARK_NODE) && !safe) {
        fat_save(fat_name(BOOT_MARK_NODE), (const uint8_t *)"1", 1);
    }
    if (safe) {
        kprintf("boot: safe mode, skipping acpi devices, the network, wi-fi and sound\n");
    } else {
        kprintf("boot: reading acpi devices\n");
        acpi_late_init();
        kprintf("boot: starting the network\n");
        net_init();
        kprintf("boot: looking for wi-fi\n");
        wifi_init();
        kprintf("boot: starting sound\n");
        hda_init();
        wifi_autostart();
    }
    if (fat_owns(BOOT_MARK_NODE)) {
        fs_unlink(BOOT_MARK_NODE);
        fat_delete(fat_name(BOOT_MARK_NODE));
    }
    kprintf("boot: starting the desktop\n");
    proc_init();
    int pid = proc_spawn("bin/desktop", "");
    if (pid < 0)
        panic("could not start bin/desktop");
    kprintf("proc: started desktop as pid %d\n", pid);
    kprintf("boot: starting the other cpu cores\n");
    smp_start();
    for (;;)
        __asm__ volatile("sti; hlt");
}
