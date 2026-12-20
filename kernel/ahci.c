#include "kernel.h"

#define MAX_PORTS 4
#define BUFFER_PAGES 16
#define SECTOR 512

#define PORT_CLB 0x00
#define PORT_FB 0x08
#define PORT_IS 0x10
#define PORT_CMD 0x18
#define PORT_TFD 0x20
#define PORT_SIG 0x24
#define PORT_SSTS 0x28
#define PORT_SERR 0x30
#define PORT_CI 0x38

#define CMD_ST (1u << 0)
#define CMD_FRE (1u << 4)
#define CMD_FR (1u << 14)
#define CMD_CR (1u << 15)

#define ATA_IDENTIFY 0xec
#define ATA_READ_DMA_EXT 0x25
#define ATA_WRITE_DMA_EXT 0x35

struct command_header {
    uint16_t flags;
    uint16_t prdt_length;
    uint32_t transferred;
    uint64_t table;
    uint32_t reserved[4];
};

struct prdt_entry {
    uint64_t address;
    uint32_t reserved;
    uint32_t count;
};

struct sata_port {
    struct block_device block;
    volatile uint8_t *registers;
    struct command_header *headers;
    uint8_t *table;
    uint64_t table_phys;
    uint8_t *buffer;
    uint64_t buffer_phys;
};

static struct sata_port ports[MAX_PORTS];
static int port_count;

static uint32_t port_read(struct sata_port *port, uint32_t offset)
{
    return *(volatile uint32_t *)(port->registers + offset);
}

static void port_write(struct sata_port *port, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(port->registers + offset) = value;
}

static bool wait_clear(struct sata_port *port, uint32_t offset, uint32_t mask)
{
    for (int i = 0; i < 1000000; i++)
        if (!(port_read(port, offset) & mask))
            return true;
    return false;
}

static bool run_command(struct sata_port *port, uint8_t command, uint64_t lba, uint32_t count, bool write)
{
    struct command_header *header = &port->headers[0];
    header->flags = 5 | (write ? 1u << 6 : 0);
    header->prdt_length = 1;
    header->transferred = 0;
    header->table = port->table_phys;
    memset(port->table, 0, 256);
    uint8_t *fis = port->table;
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = command;
    fis[4] = (uint8_t)lba;
    fis[5] = (uint8_t)(lba >> 8);
    fis[6] = (uint8_t)(lba >> 16);
    fis[7] = 0x40;
    fis[8] = (uint8_t)(lba >> 24);
    fis[9] = (uint8_t)(lba >> 32);
    fis[10] = (uint8_t)(lba >> 40);
    fis[12] = (uint8_t)count;
    fis[13] = (uint8_t)(count >> 8);
    struct prdt_entry *prdt = (struct prdt_entry *)(port->table + 128);
    prdt->address = port->buffer_phys;
    prdt->count = (command == ATA_IDENTIFY ? SECTOR : count * SECTOR) - 1;
    if (!wait_clear(port, PORT_TFD, 0x88))
        return false;
    port_write(port, PORT_IS, 0xffffffff);
    __sync_synchronize();
    port_write(port, PORT_CI, 1);
    for (int i = 0; i < 10000000; i++) {
        if (!(port_read(port, PORT_CI) & 1))
            return !(port_read(port, PORT_TFD) & 1);
        if (port_read(port, PORT_IS) & (1u << 30))
            return false;
    }
    return false;
}

static bool sata_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buffer)
{
    struct sata_port *port = dev->driver;
    uint32_t chunk_max = BUFFER_PAGES * PAGE_SIZE / SECTOR;
    while (count) {
        uint32_t chunk = count < chunk_max ? count : chunk_max;
        if (!run_command(port, ATA_READ_DMA_EXT, lba, chunk, false))
            return false;
        memcpy(buffer, port->buffer, chunk * SECTOR);
        buffer = (uint8_t *)buffer + chunk * SECTOR;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

static bool sata_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buffer)
{
    struct sata_port *port = dev->driver;
    uint32_t chunk_max = BUFFER_PAGES * PAGE_SIZE / SECTOR;
    while (count) {
        uint32_t chunk = count < chunk_max ? count : chunk_max;
        memcpy(port->buffer, buffer, chunk * SECTOR);
        if (!run_command(port, ATA_WRITE_DMA_EXT, lba, chunk, true))
            return false;
        buffer = (const uint8_t *)buffer + chunk * SECTOR;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

static bool start_port(struct sata_port *port)
{
    port_write(port, PORT_CMD, port_read(port, PORT_CMD) & ~(CMD_ST | CMD_FRE));
    if (!wait_clear(port, PORT_CMD, CMD_CR | CMD_FR))
        return false;
    uint64_t list = pmm_alloc();
    uint64_t table = pmm_alloc();
    port->buffer_phys = pmm_alloc_contiguous(BUFFER_PAGES);
    if (!list || !table || !port->buffer_phys)
        return false;
    port->headers = phys_to_virt(list);
    port->table = phys_to_virt(table);
    port->table_phys = table;
    port->buffer = phys_to_virt(port->buffer_phys);
    port_write(port, PORT_CLB, (uint32_t)list);
    port_write(port, PORT_CLB + 4, (uint32_t)(list >> 32));
    port_write(port, PORT_FB, (uint32_t)(list + 1024));
    port_write(port, PORT_FB + 4, (uint32_t)((list + 1024) >> 32));
    port_write(port, PORT_SERR, 0xffffffff);
    port_write(port, PORT_IS, 0xffffffff);
    port_write(port, PORT_CMD, port_read(port, PORT_CMD) | CMD_FRE);
    port_write(port, PORT_CMD, port_read(port, PORT_CMD) | CMD_ST);
    return true;
}

static void probe_port(volatile uint8_t *abar, int index)
{
    if (port_count == MAX_PORTS)
        return;
    struct sata_port *port = &ports[port_count];
    port->registers = abar + 0x100 + index * 0x80;
    if ((port_read(port, PORT_SSTS) & 0xf) != 3 || port_read(port, PORT_SIG) != 0x00000101)
        return;
    if (!start_port(port) || !run_command(port, ATA_IDENTIFY, 0, 0, false))
        return;
    const uint16_t *identify = (const uint16_t *)port->buffer;
    uint64_t sectors = identify[100] | (uint64_t)identify[101] << 16 | (uint64_t)identify[102] << 32 |
                       (uint64_t)identify[103] << 48;
    if (!sectors)
        sectors = identify[60] | (uint64_t)identify[61] << 16;
    port->block = (struct block_device){ .sectors = sectors, .sector_size = SECTOR, .read = sata_read,
                                         .write = sata_write, .driver = port };
    format(port->block.name, sizeof(port->block.name), "sata%d", port_count);
    port_count++;
    block_register(&port->block);
}

void ahci_init(void)
{
    for (int i = 0; i < 2; i++) {
        struct pci_device *pci = pci_find_class(0x01, 0x06, 0x01, i);
        if (!pci)
            return;
        volatile uint8_t *abar = pci_map_bar(pci, 5, 0x2000);
        *(volatile uint32_t *)(abar + 0x04) |= 1u << 31;
        uint32_t implemented = *(volatile uint32_t *)(abar + 0x0c);
        for (int index = 0; index < 32; index++)
            if (implemented & (1u << index))
                probe_port(abar, index);
    }
}
