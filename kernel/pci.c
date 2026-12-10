#include "kernel.h"

#define CONFIG_ADDRESS 0xcf8
#define CONFIG_DATA 0xcfc

static void select_register(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset)
{
    outl(CONFIG_ADDRESS, 0x80000000u | (uint32_t)bus << 16 | (uint32_t)slot << 11 | (uint32_t)func << 8 | (offset & 0xfc));
}

uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset)
{
    select_register(bus, slot, func, offset);
    return inl(CONFIG_DATA);
}

void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value)
{
    select_register(bus, slot, func, offset);
    outl(CONFIG_DATA, value);
}

bool pci_find(uint16_t vendor, uint16_t device, uint8_t *bus, uint8_t *slot, uint8_t *func)
{
    uint32_t wanted = (uint32_t)device << 16 | vendor;
    for (int b = 0; b < 256; b++) {
        for (int s = 0; s < 32; s++) {
            if ((pci_read(b, s, 0, 0) & 0xffff) == 0xffff)
                continue;
            int functions = (pci_read(b, s, 0, 0x0c) >> 16) & 0x80 ? 8 : 1;
            for (int f = 0; f < functions; f++) {
                if (pci_read(b, s, f, 0) != wanted)
                    continue;
                *bus = b;
                *slot = s;
                *func = f;
                return true;
            }
        }
    }
    return false;
}
