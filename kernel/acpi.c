#include <limine.h>

#include "kernel.h"

__attribute__((used, section(".limine_requests"))) static volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST,
    .revision = 0,
};

struct power_info {
    uint16_t pm1a_control;
    uint16_t pm1b_control;
    uint16_t sleep_type_a;
    uint16_t sleep_type_b;
    bool can_sleep;
    uint32_t smi_command;
    uint8_t acpi_enable;
    uint8_t reset_space;
    uint64_t reset_address;
    uint8_t reset_value;
};

static struct power_info power;
static const uint8_t *dsdt_table;
static const uint8_t *acpi_root;
static bool acpi_wide;

static inline void outw(uint16_t port, uint16_t value)
{
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint16_t inw(uint16_t port)
{
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t read64(const uint8_t *p)
{
    return read32(p) | (uint64_t)read32(p + 4) << 32;
}

static const uint8_t *map_table(uint64_t phys)
{
    if (!phys)
        return 0;
    const uint8_t *header = vmm_map_mmio(phys, 36);
    return vmm_map_mmio(phys, read32(header + 4));
}

static const uint8_t *find_table(const uint8_t *root, bool wide, const char *signature)
{
    uint32_t length = read32(root + 4);
    int step = wide ? 8 : 4;
    for (uint32_t offset = 36; offset + step <= length; offset += step) {
        uint64_t phys = wide ? read64(root + offset) : read32(root + offset);
        const uint8_t *table = map_table(phys);
        if (table && !memcmp(table, signature, 4))
            return table;
    }
    return 0;
}

static const uint8_t *package_value(const uint8_t *p, uint16_t *value)
{
    if (*p == 0x0a) {
        *value = p[1];
        return p + 2;
    }
    *value = *p;
    return p + 1;
}

static void find_sleep_state(const uint8_t *dsdt)
{
    uint32_t length = read32(dsdt + 4);
    for (uint32_t i = 36; i + 12 < length; i++) {
        if (memcmp(dsdt + i, "_S5_", 4) || dsdt[i + 4] != 0x12)
            continue;
        if (dsdt[i - 1] != 0x08 && !(dsdt[i - 2] == 0x08 && dsdt[i - 1] == '\\'))
            continue;
        const uint8_t *p = dsdt + i + 5;
        p += 1 + (*p >> 6);
        p++;
        p = package_value(p, &power.sleep_type_a);
        package_value(p, &power.sleep_type_b);
        power.can_sleep = true;
        return;
    }
}

static void read_fadt(const uint8_t *fadt)
{
    uint32_t length = read32(fadt + 4);
    power.smi_command = read32(fadt + 48);
    power.acpi_enable = fadt[52];
    power.pm1a_control = (uint16_t)read32(fadt + 64);
    power.pm1b_control = (uint16_t)read32(fadt + 68);
    if (length >= 129 && (read32(fadt + 112) & (1u << 10))) {
        power.reset_space = fadt[116];
        power.reset_address = read64(fadt + 120);
        power.reset_value = fadt[128];
    }
    uint64_t dsdt = length >= 148 ? read64(fadt + 140) : 0;
    if (!dsdt)
        dsdt = read32(fadt + 40);
    const uint8_t *table = map_table(dsdt);
    if (table)
        find_sleep_state(table);
    dsdt_table = table;
}

static void load_aml(const uint8_t *root, bool wide)
{
    static const uint8_t *ssdts[32];
    int count = 0;
    uint32_t length = read32(root + 4);
    int step = wide ? 8 : 4;
    for (uint32_t offset = 36; offset + step <= length && count < 32; offset += step) {
        uint64_t phys = wide ? read64(root + offset) : read32(root + offset);
        const uint8_t *table = map_table(phys);
        if (table && !memcmp(table, "SSDT", 4))
            ssdts[count++] = table;
    }
    aml_init(dsdt_table, ssdts, count, find_table(root, wide, "ECDT"));
}

static int release_iommu(const uint8_t *dmar)
{
    uint32_t length = read32(dmar + 4);
    int released = 0;
    for (uint32_t offset = 48; offset + 16 <= length;) {
        uint16_t type = (uint16_t)(dmar[offset] | dmar[offset + 1] << 8);
        uint16_t size = (uint16_t)(dmar[offset + 2] | dmar[offset + 3] << 8);
        if (size < 4)
            break;
        if (type == 0 && size >= 16) {
            uint64_t base = read64(dmar + offset + 8);
            volatile uint8_t *unit = vmm_map_mmio(base, 0x1000);
            volatile uint32_t *command = (volatile uint32_t *)(unit + 0x18);
            volatile uint32_t *status = (volatile uint32_t *)(unit + 0x1c);
            volatile uint32_t *protect = (volatile uint32_t *)(unit + 0x64);
            uint32_t state = *status;
            bool changed = false;
            if (state & (1u << 31)) {
                *command = (state & 0x96ffffffu) & ~(1u << 31);
                for (int i = 0; i < 1000000 && (*status & (1u << 31)); i++)
                    __asm__ volatile("pause");
                changed = true;
            }
            if (*protect & (1u << 31)) {
                *protect = 0;
                for (int i = 0; i < 1000000 && (*protect & 1u); i++)
                    __asm__ volatile("pause");
                changed = true;
            }
            if (changed)
                released++;
        }
        offset += size;
    }
    return released;
}

void acpi_init(void)
{
    struct limine_rsdp_response *response = rsdp_request.response;
    if (!response) {
        kprintf("acpi: no rsdp\n");
        return;
    }
    uint64_t phys = (uint64_t)response->address;
    uint64_t hhdm = (uint64_t)phys_to_virt(0);
    if (phys >= hhdm)
        phys -= hhdm;
    const uint8_t *rsdp = vmm_map_mmio(phys, 36);
    bool wide = rsdp[15] >= 2 && read64(rsdp + 24);
    const uint8_t *root = map_table(wide ? read64(rsdp + 24) : read32(rsdp + 16));
    const uint8_t *fadt = root ? find_table(root, wide, "FACP") : 0;
    if (!fadt) {
        kprintf("acpi: no fadt\n");
        return;
    }
    read_fadt(fadt);
    const uint8_t *dmar = find_table(root, wide, "DMAR");
    if (dmar) {
        int released = release_iommu(dmar);
        if (released)
            kprintf("iommu: turned off the firmware's dma protection on %d unit%s\n", released,
                    released == 1 ? "" : "s");
        else
            kprintf("iommu: present, dma protection already off\n");
    }
    kprintf("acpi: power off %s, reset register %s\n", power.can_sleep ? "ready" : "missing",
            power.reset_address ? "ready" : "missing");
    acpi_root = root;
    acpi_wide = wide;
}

static void enter_acpi_mode(void);

void acpi_late_init(void)
{
    if (!acpi_root || !dsdt_table)
        return;
    enter_acpi_mode();
    load_aml(acpi_root, acpi_wide);
}

static void enter_acpi_mode(void)
{
    if (!(inw(power.pm1a_control) & 1) && power.smi_command && power.acpi_enable) {
        outb((uint16_t)power.smi_command, power.acpi_enable);
        for (int i = 0; i < 1000000 && !(inw(power.pm1a_control) & 1); i++)
            ;
    }
}

void power_off(void)
{
    __asm__ volatile("cli");
    if (power.can_sleep && power.pm1a_control) {
        enter_acpi_mode();
        outw(power.pm1a_control, (uint16_t)(power.sleep_type_a << 10 | 1u << 13));
        if (power.pm1b_control)
            outw(power.pm1b_control, (uint16_t)(power.sleep_type_b << 10 | 1u << 13));
    }
    outw(0x604, 0x2000);
    outw(0xb004, 0x2000);
    outw(0x4004, 0x3400);
    for (;;)
        __asm__ volatile("hlt");
}

void power_reboot(void)
{
    __asm__ volatile("cli");
    if (power.reset_space == 1)
        outb((uint16_t)power.reset_address, power.reset_value);
    else if (power.reset_space == 0 && power.reset_address)
        *(volatile uint8_t *)vmm_map_mmio(power.reset_address, 1) = power.reset_value;
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++)
        ;
    outb(0x64, 0xfe);
    outb(0xcf9, 0x06);
    struct __attribute__((packed)) {
        uint16_t limit;
        uint64_t base;
    } empty = { 0, 0 };
    __asm__ volatile("lidt %0; int3" : : "m"(empty));
    for (;;)
        __asm__ volatile("hlt");
}
