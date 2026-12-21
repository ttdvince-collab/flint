#include "kernel.h"

#define CONFIG_ADDRESS 0xcf8
#define CONFIG_DATA 0xcfc
#define MAX_PCI 64

static struct pci_device devices[MAX_PCI];
static int device_count;

static void select_register(const struct pci_device *dev, uint8_t offset)
{
    outl(CONFIG_ADDRESS, 0x80000000u | (uint32_t)dev->bus << 16 | (uint32_t)dev->slot << 11 |
                             (uint32_t)dev->func << 8 | (offset & 0xfc));
}

uint32_t pci_read(const struct pci_device *dev, uint8_t offset)
{
    select_register(dev, offset);
    return inl(CONFIG_DATA);
}

void pci_write(const struct pci_device *dev, uint8_t offset, uint32_t value)
{
    select_register(dev, offset);
    outl(CONFIG_DATA, value);
}

static const char *class_name(uint8_t class, uint8_t subclass)
{
    switch (class) {
    case 0x01:
        return subclass == 0x06 ? "sata controller" : subclass == 0x08 ? "nvme controller" : "storage";
    case 0x02:
        return "network";
    case 0x03:
        return "display";
    case 0x04:
        return "audio";
    case 0x06:
        return "bridge";
    case 0x0c:
        return subclass == 0x03 ? "usb controller" : "serial bus";
    case 0x0d:
        return "wireless";
    default:
        return "other";
    }
}

static void add_device(uint8_t bus, uint8_t slot, uint8_t func)
{
    if (device_count == MAX_PCI)
        return;
    struct pci_device *dev = &devices[device_count];
    *dev = (struct pci_device){ .bus = bus, .slot = slot, .func = func };
    uint32_t id = pci_read(dev, 0);
    uint32_t class = pci_read(dev, 8);
    dev->vendor = (uint16_t)id;
    dev->device = (uint16_t)(id >> 16);
    dev->class = (uint8_t)(class >> 24);
    dev->subclass = (uint8_t)(class >> 16);
    dev->prog_if = (uint8_t)(class >> 8);
    device_count++;
    device_add("pci %x:%x.%d %x:%x %s", bus, slot, func, dev->vendor, dev->device,
               class_name(dev->class, dev->subclass));
}

void pci_init(void)
{
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            struct pci_device probe = { .bus = (uint8_t)bus, .slot = (uint8_t)slot };
            if ((pci_read(&probe, 0) & 0xffff) == 0xffff)
                continue;
            int functions = (pci_read(&probe, 0x0c) >> 16) & 0x80 ? 8 : 1;
            for (int func = 0; func < functions; func++) {
                probe.func = (uint8_t)func;
                if ((pci_read(&probe, 0) & 0xffff) != 0xffff)
                    add_device((uint8_t)bus, (uint8_t)slot, (uint8_t)func);
            }
        }
    }
    int bridges = 0;
    for (int i = 0; i < device_count; i++) {
        struct pci_device *dev = &devices[i];
        if (dev->class != 0x06 || dev->subclass != 0x04)
            continue;
        uint32_t command = pci_read(dev, 0x04);
        if ((command & 0x6) != 0x6) {
            pci_write(dev, 0x04, (command & 0xffff) | 0x6);
            bridges++;
        }
    }
    kprintf("pci: %d devices, bus mastering turned on for %d bridges\n", device_count, bridges);
}

struct pci_device *pci_find_id(const uint32_t *ids, size_t count)
{
    for (int i = 0; i < device_count; i++)
        for (size_t j = 0; j < count; j++)
            if (((uint32_t)devices[i].vendor << 16 | devices[i].device) == ids[j])
                return &devices[i];
    return 0;
}

struct pci_device *pci_find_class(uint8_t class, uint8_t subclass, uint8_t prog_if, int index)
{
    for (int i = 0; i < device_count; i++) {
        struct pci_device *dev = &devices[i];
        if (dev->class == class && dev->subclass == subclass && dev->prog_if == prog_if && index-- == 0)
            return dev;
    }
    return 0;
}

void *pci_map_bar(const struct pci_device *dev, int index, size_t length)
{
    uint8_t offset = (uint8_t)(0x10 + index * 4);
    uint32_t bar = pci_read(dev, offset);
    uint64_t phys = bar & ~0xfULL;
    if ((bar & 6) == 4)
        phys |= (uint64_t)pci_read(dev, offset + 4) << 32;
    pci_write(dev, 0x04, (pci_read(dev, 0x04) & 0xffff) | 0x6);
    return vmm_map_mmio(phys, length);
}
