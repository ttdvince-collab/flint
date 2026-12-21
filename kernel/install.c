#include "kernel.h"

static const uint8_t esp_guid[16] = { 0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                      0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b };

static uint32_t crc_table[256];

static uint32_t crc32(const uint8_t *data, size_t length)
{
    if (!crc_table[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    }
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < length; i++)
        crc = crc_table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}

static void put32(uint8_t *p, uint32_t value)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(value >> (8 * i));
}

static void put64(uint8_t *p, uint64_t value)
{
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(value >> (8 * i));
}

static void make_guid(uint8_t *guid)
{
    random_fill(guid, 16);
    guid[7] = (uint8_t)((guid[7] & 0x0f) | 0x40);
    guid[8] = (uint8_t)((guid[8] & 0x3f) | 0x80);
}

static void gpt_header(uint8_t *header, uint64_t self, uint64_t other, uint64_t first_usable, uint64_t last_usable,
                       const uint8_t *disk_guid, uint64_t entries_lba, uint32_t entries_crc)
{
    memset(header, 0, 92);
    memcpy(header, "EFI PART", 8);
    put32(header + 8, 0x00010000);
    put32(header + 12, 92);
    put64(header + 24, self);
    put64(header + 32, other);
    put64(header + 40, first_usable);
    put64(header + 48, last_usable);
    memcpy(header + 56, disk_guid, 16);
    put64(header + 72, entries_lba);
    put32(header + 80, 128);
    put32(header + 84, 128);
    put32(header + 88, entries_crc);
    put32(header + 16, crc32(header, 92));
}

static bool write_gpt(struct block_device *dev, uint64_t *part_start, uint64_t *part_sectors)
{
    uint32_t ss = dev->sector_size;
    uint64_t total = dev->sectors;
    uint32_t entry_sectors = (128 * 128 + ss - 1) / ss;
    uint64_t first_usable = 2 + entry_sectors;
    uint64_t last_usable = total - 2 - entry_sectors;
    uint64_t align = 1048576 / ss;
    uint64_t start = (first_usable + align - 1) / align * align;
    if (last_usable <= start + 65536)
        return false;
    uint64_t end = last_usable;
    uint8_t *entries = kmalloc((size_t)entry_sectors * ss);
    uint8_t *sector = kmalloc(ss);
    if (!entries || !sector)
        return false;
    memset(entries, 0, (size_t)entry_sectors * ss);
    memcpy(entries, esp_guid, 16);
    make_guid(entries + 16);
    put64(entries + 32, start);
    put64(entries + 40, end);
    const char *label = "flint";
    for (int i = 0; label[i]; i++)
        entries[56 + 2 * i] = (uint8_t)label[i];
    uint32_t entries_crc = crc32(entries, 128 * 128);
    uint8_t disk_guid[16];
    make_guid(disk_guid);
    memset(sector, 0, ss);
    uint8_t *mbr = sector + 446;
    mbr[1] = 0x00;
    mbr[2] = 0x02;
    mbr[4] = 0xee;
    mbr[5] = 0xff;
    mbr[6] = 0xff;
    mbr[7] = 0xff;
    put32(mbr + 8, 1);
    put32(mbr + 12, total - 1 > 0xffffffffull ? 0xffffffffu : (uint32_t)(total - 1));
    sector[510] = 0x55;
    sector[511] = 0xaa;
    bool ok = dev->write(dev, 0, 1, sector);
    memset(sector, 0, ss);
    gpt_header(sector, 1, total - 1, first_usable, last_usable, disk_guid, 2, entries_crc);
    ok = ok && dev->write(dev, 1, 1, sector) && dev->write(dev, 2, entry_sectors, entries);
    memset(sector, 0, ss);
    gpt_header(sector, total - 1, 1, first_usable, last_usable, disk_guid, total - 1 - entry_sectors, entries_crc);
    ok = ok && dev->write(dev, total - 1 - entry_sectors, entry_sectors, entries) && dev->write(dev, total - 1, 1, sector);
    kfree(entries);
    kfree(sector);
    *part_start = start;
    *part_sectors = end - start + 1;
    return ok;
}

static int list_disks(struct flint_disk *out, int max)
{
    struct block_device *booted = fat_device();
    int count = 0;
    for (int i = 0; i < block_count() && count < max; i++) {
        struct block_device *dev = block_get(i);
        memset(&out[count], 0, sizeof(out[count]));
        str_copy(out[count].name, dev->name, sizeof(out[count].name));
        out[count].bytes = dev->sectors * dev->sector_size;
        out[count].booted = dev == booted;
        count++;
    }
    return count;
}

static bool copy_saved_files(void)
{
    int count = fs_count();
    bool ok = true;
    for (int i = 0; i < count; i++) {
        struct file_node *node = fs_entry(i);
        if (!node || !fat_owns(node->name))
            continue;
        if (!fat_save(fat_name(node->name), node->data, node->size))
            ok = false;
    }
    perm_save();
    return ok;
}

static int run_install(struct flint_install *request)
{
    request->message[sizeof(request->message) - 1] = 0;
    request->confirm[sizeof(request->confirm) - 1] = 0;
    if (strcmp(request->confirm, "ERASE")) {
        str_copy(request->message, "Type ERASE to confirm", sizeof(request->message));
        return -1;
    }
    if (!wifi_connected()) {
        str_copy(request->message, "Connect to Wi-Fi first", sizeof(request->message));
        return -1;
    }
    struct block_device *dev = block_get(request->disk);
    if (!dev) {
        str_copy(request->message, "Pick a disk first", sizeof(request->message));
        return -1;
    }
    struct file_node *loader = fs_find("system/boot/BOOTX64.EFI");
    struct file_node *config = fs_find("system/boot/limine.conf");
    if (!loader || !config || !boot_kernel || !boot_initrd) {
        str_copy(request->message, "The flint boot files are missing from this copy", sizeof(request->message));
        return -1;
    }
    if (dev->sectors * dev->sector_size < (uint64_t)boot_initrd_size + (256ull << 20)) {
        str_copy(request->message, "That disk is too small", sizeof(request->message));
        return -1;
    }
    kprintf("install: erasing %s and installing flint\n", dev->name);
    uint64_t start, sectors;
    if (!write_gpt(dev, &start, &sectors)) {
        str_copy(request->message, "Could not write the new partition table", sizeof(request->message));
        return -1;
    }
    if (!fat_format(dev, start, sectors) || !fat_use(dev, start)) {
        str_copy(request->message, "Could not format the disk", sizeof(request->message));
        return -1;
    }
    bool ok = fat_write_in("EFI", "BOOT", "BOOTX64.EFI", loader->data, loader->size) &&
              fat_write_in("EFI", "BOOT", "limine.conf", config->data, config->size) &&
              fat_write_in("EFI", "limine", "BOOTX64.EFI", loader->data, loader->size) &&
              fat_write_in("EFI", "limine", "limine.conf", config->data, config->size) &&
              fat_write_in("EFI", "limine", "flint.elf", boot_kernel, boot_kernel_size) &&
              fat_write_in("EFI", "limine", "initrd.tar", boot_initrd, boot_initrd_size);
    if (!ok) {
        str_copy(request->message, "Could not copy the flint boot files", sizeof(request->message));
        return -1;
    }
    copy_saved_files();
    kprintf("install: flint is installed on %s\n", dev->name);
    str_copy(request->message, "flint is installed. Restart to use it.", sizeof(request->message));
    return 0;
}

int64_t install_call(int op, void *argument, size_t size)
{
    switch (op) {
    case INSTALL_DISKS:
        return list_disks(argument, (int)(size / sizeof(struct flint_disk)));
    case INSTALL_RUN:
        if (size < sizeof(struct flint_install))
            return -1;
        return run_install(argument);
    default:
        return -1;
    }
}
