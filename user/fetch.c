#include "flint.h"

#define ACCENT "\x1b[93m"
#define RESET "\x1b[0m"
#define INFO_LINES 15

static void uptime_text(char *text, size_t size, uint64_t ms)
{
    uint64_t seconds = ms / 1000;
    format(text, size, "%luh %lum %lus", seconds / 3600, seconds / 60 % 60, seconds % 60);
}

static void colors_line(char *text, size_t size, int base)
{
    size_t used = 0;
    for (int color = 0; color < 8 && used < size; color++)
        used += (size_t)format(text + used, size - used, "\x1b[%dm   ", base + color);
    format(text + used, size - used, RESET);
}

int main(void)
{
    struct flint_sysinfo info;
    struct flint_fb_info screen;
    char lines[INFO_LINES][96];
    char cpu[64];
    char uptime[32];
    sysinfo(&info);
    fb_info(&screen);
    cpu_name(cpu, sizeof(cpu));
    uptime_text(uptime, sizeof(uptime), info.uptime_ms);
    format(lines[0], 96, ACCENT "root" RESET "@" ACCENT "flint" RESET);
    format(lines[1], 96, "----------");
    format(lines[2], 96, ACCENT "os" RESET "         flint %s x86_64", FLINT_VERSION);
    format(lines[3], 96, ACCENT "kernel" RESET "     flint %s", FLINT_VERSION);
    format(lines[4], 96, ACCENT "uptime" RESET "     %s", uptime);
    format(lines[5], 96, ACCENT "processes" RESET "  %u", info.process_count);
    format(lines[6], 96, ACCENT "files" RESET "      %u in ramfs", info.file_count);
    format(lines[7], 96, ACCENT "shell" RESET "      flint terminal");
    format(lines[8], 96, ACCENT "resolution" RESET " %ux%u", screen.width, screen.height);
    format(lines[9], 96, ACCENT "cpu" RESET "        %s (%u %s)", cpu, info.cpu_count,
           info.cpu_count == 1 ? "core" : "cores");
    format(lines[10], 96, ACCENT "memory" RESET "     %lu MiB / %lu MiB", info.memory_used >> 20, info.memory_total >> 20);
    struct flint_net_info net;
    char ip[16];
    net_info(&net);
    format_ip(ip, sizeof(ip), net.ip);
    format(lines[11], 96, ACCENT "network" RESET "    %s", !net.present ? "none" : net.configured ? ip : "dhcp pending");
    format(lines[12], 96, ACCENT "company" RESET "    vinbid");
    format(lines[13], 96, ACCENT "license" RESET "    MIT, (c) 2026 vinbid");
    colors_line(lines[14], 96, 100);
    int logo_rows = 0;
    while (flint_logo_ascii[logo_rows])
        logo_rows++;
    int rows = logo_rows > INFO_LINES + 2 ? logo_rows : INFO_LINES + 2;
    int info_start = (rows - INFO_LINES) / 2;
    for (int row = 0; row < rows; row++) {
        const char *art = row < logo_rows ? flint_logo_ascii[row] : "";
        int info_row = row - info_start;
        const char *text = info_row >= 0 && info_row < INFO_LINES ? lines[info_row] : "";
        printf(ACCENT "%-36s" RESET "%s\n", art, text);
    }
    return 0;
}
