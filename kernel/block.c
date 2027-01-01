#include "kernel.h"

#define MAX_BLOCK_DEVICES 8
#define VOLUME_LABEL "FLINT      "

static struct block_device *devices[MAX_BLOCK_DEVICES];
static int device_count;

void block_register(struct block_device *dev)
{
    if (device_count == MAX_BLOCK_DEVICES)
        return;
    devices[device_count++] = dev;
    uint64_t megabytes = dev->sectors * dev->sector_size >> 20;
    device_add("disk %s: %lu MB", dev->name, megabytes);
    kprintf("disk: %s, %lu MB\n", dev->name, megabytes);
}

int block_count(void)
{
    return device_count;
}

struct block_device *block_get(int index)
{
    return index >= 0 && index < device_count ? devices[index] : 0;
}

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t read64(const uint8_t *p)
{
    return read32(p) | (uint64_t)read32(p + 4) << 32;
}

static bool is_flint_volume(struct block_device *dev, uint64_t start, uint8_t *sector)
{
    if (!dev->read(dev, start, 1, sector) || sector[510] != 0x55 || sector[511] != 0xaa)
        return false;
    return !memcmp(sector + 82, "FAT32   ", 8) && !memcmp(sector + 71, VOLUME_LABEL, 11);
}

static bool scan_gpt(struct block_device *dev, uint8_t *sector, uint64_t *start)
{
    if (!dev->read(dev, 1, 1, sector) || memcmp(sector, "EFI PART", 8))
        return false;
    uint64_t table = read64(sector + 72);
    uint32_t count = read32(sector + 80);
    uint32_t entry_size = read32(sector + 84);
    if (entry_size < 128 || entry_size > dev->sector_size || count > 256)
        return false;
    uint32_t per_sector = dev->sector_size / entry_size;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *entry_sector = sector + dev->sector_size;
        if (!dev->read(dev, table + i / per_sector, 1, entry_sector))
            return false;
        const uint8_t *entry = entry_sector + (i % per_sector) * entry_size;
        uint64_t first = read64(entry + 32);
        if (first && is_flint_volume(dev, first, sector + dev->sector_size)) {
            *start = first;
            return true;
        }
    }
    return false;
}

static bool scan_mbr(struct block_device *dev, uint8_t *sector, uint64_t *start)
{
    if (!dev->read(dev, 0, 1, sector) || sector[510] != 0x55 || sector[511] != 0xaa)
        return false;
    for (int i = 0; i < 4; i++) {
        const uint8_t *entry = sector + 446 + i * 16;
        uint32_t first = read32(entry + 8);
        if (entry[4] && entry[4] != 0xee && first &&
            is_flint_volume(dev, first, sector + dev->sector_size)) {
            *start = first;
            return true;
        }
    }
    return false;
}

static bool find_volume(struct block_device *dev, uint64_t *start)
{
    uint8_t *sector = kmalloc(dev->sector_size * 2);
    if (!sector)
        return false;
    bool found = scan_gpt(dev, sector, start) || scan_mbr(dev, sector, start);
    if (!found && is_flint_volume(dev, 0, sector)) {
        *start = 0;
        found = true;
    }
    kfree(sector);
    return found;
}

static const uint8_t esp_type[16] = { 0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                     0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b };

static bool is_fat32(struct block_device *dev, uint64_t start, uint8_t *sector)
{
    return dev->read(dev, start, 1, sector) && sector[510] == 0x55 && sector[511] == 0xaa &&
           !memcmp(sector + 82, "FAT32   ", 8);
}

static bool try_installed(struct block_device *dev)
{
    uint8_t *sector = kmalloc(dev->sector_size * 2);
    if (!sector)
        return false;
    bool mounted = false;
    if (dev->read(dev, 1, 1, sector) && !memcmp(sector, "EFI PART", 8)) {
        uint64_t table = read64(sector + 72);
        uint32_t count = read32(sector + 80);
        uint32_t entry_size = read32(sector + 84);
        uint32_t per_sector = entry_size >= 128 ? dev->sector_size / entry_size : 0;
        for (uint32_t i = 0; per_sector && count <= 256 && i < count && !mounted; i++) {
            uint8_t *entry_sector = sector + dev->sector_size;
            if (!dev->read(dev, table + i / per_sector, 1, entry_sector))
                break;
            const uint8_t *entry = entry_sector + (i % per_sector) * entry_size;
            uint64_t first = read64(entry + 32);
            if (first && !memcmp(entry, esp_type, 16) && is_fat32(dev, first, sector))
                mounted = fat_mount_installed(dev, first);
        }
    } else if (dev->read(dev, 0, 1, sector) && sector[510] == 0x55 && sector[511] == 0xaa) {
        uint8_t table[64];
        memcpy(table, sector + 446, 64);
        for (int i = 0; i < 4 && !mounted; i++) {
            uint32_t first = read32(table + i * 16 + 8);
            if (table[i * 16 + 4] == 0xef && first && is_fat32(dev, first, sector))
                mounted = fat_mount_installed(dev, first);
        }
    }
    kfree(sector);
    return mounted;
}

void storage_init(void)
{
    for (int i = 0; i < device_count; i++) {
        uint64_t start;
        if (!find_volume(devices[i], &start))
            continue;
        if (fat_mount(devices[i], start)) {
            device_add("disk %s: FLINT volume mounted at disk/", devices[i]->name);
            return;
        }
    }
    for (int i = 0; i < device_count; i++) {
        if (try_installed(devices[i])) {
            device_add("disk %s: flint folder on the EFI partition mounted at disk/", devices[i]->name);
            return;
        }
    }
    kprintf("disk: no FAT32 volume labeled FLINT, files stay in memory\n");
}
