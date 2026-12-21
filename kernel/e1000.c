#include "kernel.h"

#define REG_CTRL 0x0000
#define REG_IMC 0x00d8
#define REG_RCTL 0x0100
#define REG_TCTL 0x0400
#define REG_TIPG 0x0410
#define REG_RDBAL 0x2800
#define REG_RDBAH 0x2804
#define REG_RDLEN 0x2808
#define REG_RDH 0x2810
#define REG_RDT 0x2818
#define REG_TDBAL 0x3800
#define REG_TDBAH 0x3804
#define REG_TDLEN 0x3808
#define REG_TDH 0x3810
#define REG_TDT 0x3818
#define REG_MTA 0x5200
#define REG_RAL 0x5400
#define REG_RAH 0x5404

#define CTRL_ASDE (1u << 5)
#define CTRL_SLU (1u << 6)
#define CTRL_RESET (1u << 26)
#define RCTL_ENABLE (1u << 1)
#define RCTL_UNICAST_PROMISCUOUS (1u << 3)
#define RCTL_MULTICAST_PROMISCUOUS (1u << 4)
#define RCTL_BROADCAST (1u << 15)
#define RCTL_STRIP_CRC (1u << 26)
#define TCTL_ENABLE (1u << 1)
#define TCTL_PAD (1u << 3)
#define CMD_END_OF_PACKET 1
#define CMD_INSERT_FCS 2
#define CMD_REPORT_STATUS 8
#define STATUS_DONE 1

#define RX_COUNT 32
#define TX_COUNT 16

struct __attribute__((packed)) rx_descriptor {
    uint64_t address;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
};

struct __attribute__((packed)) tx_descriptor {
    uint64_t address;
    uint16_t length;
    uint8_t checksum_offset;
    uint8_t command;
    uint8_t status;
    uint8_t checksum_start;
    uint16_t special;
};

static const uint32_t supported[] = {
    0x8086100e, 0x8086100f, 0x80861004, 0x8086100c, 0x80861015, 0x80861019, 0x8086101e, 0x80861026,
    0x8086107c, 0x8086108b, 0x8086108c, 0x8086109a, 0x808610d3, 0x808610f5, 0x808610ea, 0x808610eb,
    0x808610ef, 0x808610f0, 0x80861502, 0x80861503, 0x8086153a, 0x8086153b, 0x80861559, 0x8086155a,
    0x808615a0, 0x808615a1, 0x808615a2, 0x808615a3, 0x8086156f, 0x80861570, 0x808615b7, 0x808615b8,
    0x808615b9, 0x808615bb, 0x808615bc, 0x808615bd, 0x808615be, 0x808615d6, 0x808615d7, 0x808615d8,
    0x808615e3, 0x80860d4c, 0x80860d4d, 0x80860d4e, 0x80860d4f, 0x80860d53, 0x80860d55, 0x808615fb,
    0x808615fc, 0x808615f9, 0x808615fa, 0x80861a1c, 0x80861a1d, 0x80861a1e, 0x80861a1f, 0x8086550a,
    0x8086550b, 0x8086550c, 0x8086550d,
};

static volatile uint8_t *registers;
static volatile struct rx_descriptor *rx_ring;
static volatile struct tx_descriptor *tx_ring;
static uint8_t *rx_buffers[RX_COUNT];
static uint8_t *tx_buffers[TX_COUNT];
static unsigned rx_next;
static unsigned tx_next;

static uint32_t reg_read(uint32_t offset)
{
    return *(volatile uint32_t *)(registers + offset);
}

static void reg_write(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(registers + offset) = value;
}

static uint64_t ring_page(void)
{
    uint64_t phys = pmm_alloc();
    if (!phys)
        panic("e1000: out of memory");
    return phys;
}

static void setup_rx(void)
{
    uint64_t ring = ring_page();
    rx_ring = phys_to_virt(ring);
    for (int i = 0; i < RX_COUNT; i++) {
        uint64_t buffer = ring_page();
        rx_buffers[i] = phys_to_virt(buffer);
        rx_ring[i].address = buffer;
        rx_ring[i].status = 0;
    }
    reg_write(REG_RDBAL, (uint32_t)ring);
    reg_write(REG_RDBAH, (uint32_t)(ring >> 32));
    reg_write(REG_RDLEN, RX_COUNT * sizeof(struct rx_descriptor));
    reg_write(REG_RDH, 0);
    reg_write(REG_RDT, RX_COUNT - 1);
    reg_write(REG_RCTL, RCTL_ENABLE | RCTL_UNICAST_PROMISCUOUS | RCTL_MULTICAST_PROMISCUOUS | RCTL_BROADCAST |
                            RCTL_STRIP_CRC);
}

static void setup_tx(void)
{
    uint64_t ring = ring_page();
    tx_ring = phys_to_virt(ring);
    for (int i = 0; i < TX_COUNT; i++) {
        uint64_t buffer = ring_page();
        tx_buffers[i] = phys_to_virt(buffer);
        tx_ring[i].address = buffer;
        tx_ring[i].status = STATUS_DONE;
    }
    reg_write(REG_TDBAL, (uint32_t)ring);
    reg_write(REG_TDBAH, (uint32_t)(ring >> 32));
    reg_write(REG_TDLEN, TX_COUNT * sizeof(struct tx_descriptor));
    reg_write(REG_TDH, 0);
    reg_write(REG_TDT, 0);
    reg_write(REG_TCTL, TCTL_ENABLE | TCTL_PAD | (15u << 4) | (64u << 12));
    reg_write(REG_TIPG, 0x0060200a);
}

static void e1000_send(const void *frame, size_t length)
{
    volatile struct tx_descriptor *descriptor = &tx_ring[tx_next];
    for (int i = 0; i < 1000000 && !(descriptor->status & STATUS_DONE); i++)
        ;
    if (length > PAGE_SIZE)
        length = PAGE_SIZE;
    memcpy(tx_buffers[tx_next], frame, length);
    descriptor->length = (uint16_t)length;
    descriptor->command = CMD_END_OF_PACKET | CMD_INSERT_FCS | CMD_REPORT_STATUS;
    descriptor->status = 0;
    tx_next = (tx_next + 1) % TX_COUNT;
    reg_write(REG_TDT, tx_next);
}

static size_t e1000_receive(void *buffer, size_t size)
{
    volatile struct rx_descriptor *descriptor = &rx_ring[rx_next];
    if (!(descriptor->status & STATUS_DONE))
        return 0;
    size_t length = descriptor->length < size ? descriptor->length : size;
    memcpy(buffer, rx_buffers[rx_next], length);
    descriptor->status = 0;
    reg_write(REG_RDT, rx_next);
    rx_next = (rx_next + 1) % RX_COUNT;
    return length;
}

bool e1000_init(uint8_t mac[6], struct nic *nic)
{
    struct pci_device *dev = pci_find_id(supported, sizeof(supported) / sizeof(supported[0]));
    if (!dev)
        return false;
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x6);
    registers = pci_map_bar(dev, 0, 0x20000);
    reg_write(REG_IMC, 0xffffffff);
    reg_write(REG_CTRL, reg_read(REG_CTRL) | CTRL_RESET);
    for (int i = 0; i < 25000; i++)
        inb(0x80);
    for (int i = 0; i < 100000 && (reg_read(REG_CTRL) & CTRL_RESET); i++)
        inb(0x80);
    reg_write(REG_IMC, 0xffffffff);
    reg_write(REG_CTRL, reg_read(REG_CTRL) | CTRL_ASDE | CTRL_SLU);
    uint32_t low = reg_read(REG_RAL);
    uint32_t high = reg_read(REG_RAH);
    for (int i = 0; i < 4; i++)
        mac[i] = (uint8_t)(low >> (i * 8));
    mac[4] = (uint8_t)high;
    mac[5] = (uint8_t)(high >> 8);
    for (int i = 0; i < 128; i++)
        reg_write(REG_MTA + i * 4, 0);
    setup_rx();
    setup_tx();
    *nic = (struct nic){ dev->device == 0x100e ? "intel e1000" : "intel e1000e", e1000_send, e1000_receive };
    return true;
}
