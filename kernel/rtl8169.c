#include "kernel.h"

#define REG_MAC 0x00
#define REG_TX_DESCRIPTORS 0x20
#define REG_COMMAND 0x37
#define REG_TX_POLL 0x38
#define REG_INTERRUPT_MASK 0x3c
#define REG_TX_CONFIG 0x40
#define REG_RX_CONFIG 0x44
#define REG_LOCK 0x50
#define REG_RX_MAX_SIZE 0xda
#define REG_RX_DESCRIPTORS 0xe4
#define REG_TX_MAX_SIZE 0xec

#define COMMAND_RESET 0x10
#define COMMAND_RX 0x08
#define COMMAND_TX 0x04

#define OWN (1u << 31)
#define END_OF_RING (1u << 30)
#define FIRST (1u << 29)
#define LAST (1u << 28)

#define RX_COUNT 64
#define TX_COUNT 16
#define BUFFER_SIZE 2048

struct descriptor {
    uint32_t options;
    uint32_t vlan;
    uint64_t address;
};

static const uint32_t supported[] = {
    0x10ec8168, 0x10ec8169, 0x10ec8161, 0x10ec8167, 0x10ec8136, 0x11861300, 0x16ec0116,
};

static volatile uint8_t *registers;
static volatile struct descriptor *rx_ring;
static volatile struct descriptor *tx_ring;
static uint8_t *rx_buffers[RX_COUNT];
static uint8_t *tx_buffers[TX_COUNT];
static unsigned rx_next;
static unsigned tx_next;

static uint64_t page(void)
{
    uint64_t phys = pmm_alloc();
    if (!phys)
        panic("rtl8169: out of memory");
    return phys;
}

static uint32_t end_flag(unsigned index, unsigned count)
{
    return index == count - 1 ? END_OF_RING : 0;
}

static void setup_rings(void)
{
    uint64_t rx = page();
    uint64_t tx = page();
    rx_ring = phys_to_virt(rx);
    tx_ring = phys_to_virt(tx);
    for (unsigned i = 0; i < RX_COUNT; i++) {
        uint64_t buffer = page();
        rx_buffers[i] = phys_to_virt(buffer);
        rx_ring[i].address = buffer;
        rx_ring[i].options = OWN | end_flag(i, RX_COUNT) | BUFFER_SIZE;
    }
    for (unsigned i = 0; i < TX_COUNT; i++) {
        uint64_t buffer = page();
        tx_buffers[i] = phys_to_virt(buffer);
        tx_ring[i].address = buffer;
        tx_ring[i].options = end_flag(i, TX_COUNT);
    }
    *(volatile uint32_t *)(registers + REG_RX_DESCRIPTORS) = (uint32_t)rx;
    *(volatile uint32_t *)(registers + REG_RX_DESCRIPTORS + 4) = (uint32_t)(rx >> 32);
    *(volatile uint32_t *)(registers + REG_TX_DESCRIPTORS) = (uint32_t)tx;
    *(volatile uint32_t *)(registers + REG_TX_DESCRIPTORS + 4) = (uint32_t)(tx >> 32);
}

static void rtl_send(const void *frame, size_t length)
{
    volatile struct descriptor *descriptor = &tx_ring[tx_next];
    for (int i = 0; i < 1000000 && (descriptor->options & OWN); i++)
        ;
    if (length > BUFFER_SIZE)
        length = BUFFER_SIZE;
    memcpy(tx_buffers[tx_next], frame, length);
    __sync_synchronize();
    descriptor->options = OWN | FIRST | LAST | end_flag(tx_next, TX_COUNT) | (uint32_t)length;
    tx_next = (tx_next + 1) % TX_COUNT;
    registers[REG_TX_POLL] = 0x40;
}

static size_t rtl_receive(void *buffer, size_t size)
{
    volatile struct descriptor *descriptor = &rx_ring[rx_next];
    uint32_t options = descriptor->options;
    if (options & OWN)
        return 0;
    size_t length = (options & 0x3fff) > 4 ? (options & 0x3fff) - 4 : 0;
    if (length > size)
        length = size;
    memcpy(buffer, rx_buffers[rx_next], length);
    __sync_synchronize();
    descriptor->options = OWN | end_flag(rx_next, RX_COUNT) | BUFFER_SIZE;
    rx_next = (rx_next + 1) % RX_COUNT;
    return length;
}

static void *memory_bar(const struct pci_device *dev)
{
    for (int index = 0; index < 6; index++) {
        uint32_t bar = pci_read(dev, (uint8_t)(0x10 + index * 4));
        if (bar && !(bar & 1))
            return pci_map_bar(dev, index, 0x1000);
    }
    return 0;
}

bool rtl8169_init(uint8_t mac[6], struct nic *nic)
{
    struct pci_device *dev = pci_find_id(supported, sizeof(supported) / sizeof(supported[0]));
    if (!dev || !(registers = memory_bar(dev)))
        return false;
    registers[REG_COMMAND] = COMMAND_RESET;
    for (int i = 0; i < 1000000 && (registers[REG_COMMAND] & COMMAND_RESET); i++)
        ;
    for (int i = 0; i < 6; i++)
        mac[i] = registers[REG_MAC + i];
    registers[REG_LOCK] = 0xc0;
    *(volatile uint16_t *)(registers + REG_INTERRUPT_MASK) = 0;
    *(volatile uint16_t *)(registers + REG_RX_MAX_SIZE) = BUFFER_SIZE;
    registers[REG_TX_MAX_SIZE] = 0x3b;
    setup_rings();
    registers[REG_COMMAND] = COMMAND_RX | COMMAND_TX;
    *(volatile uint32_t *)(registers + REG_TX_CONFIG) = 0x03000700;
    *(volatile uint32_t *)(registers + REG_RX_CONFIG) = 0x0000e70f;
    registers[REG_LOCK] = 0;
    *nic = (struct nic){ "realtek rtl8169", rtl_send, rtl_receive };
    return true;
}
