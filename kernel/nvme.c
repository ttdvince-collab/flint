#include "kernel.h"

#define QUEUE_SIZE 16
#define MAX_CONTROLLERS 2

#define REG_CAP 0x00
#define REG_CC 0x14
#define REG_CSTS 0x1c
#define REG_AQA 0x24
#define REG_ASQ 0x28
#define REG_ACQ 0x30

#define ADMIN_CREATE_SQ 0x01
#define ADMIN_CREATE_CQ 0x05
#define ADMIN_IDENTIFY 0x06
#define IO_WRITE 0x01
#define IO_READ 0x02

struct queue {
    uint32_t *submissions;
    uint64_t submissions_phys;
    uint32_t *completions;
    uint64_t completions_phys;
    int id;
    unsigned tail;
    unsigned head;
    uint32_t phase;
};

struct nvme {
    struct block_device block;
    volatile uint8_t *registers;
    int stride;
    struct queue admin;
    struct queue io;
    uint16_t next_id;
    uint8_t *buffer;
    uint64_t buffer_phys;
};

static struct nvme controllers[MAX_CONTROLLERS];
static int controller_count;

static uint32_t reg_read(struct nvme *nvme, uint32_t offset)
{
    return *(volatile uint32_t *)(nvme->registers + offset);
}

static void reg_write(struct nvme *nvme, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(nvme->registers + offset) = value;
}

static void reg_write64(struct nvme *nvme, uint32_t offset, uint64_t value)
{
    reg_write(nvme, offset, (uint32_t)value);
    reg_write(nvme, offset + 4, (uint32_t)(value >> 32));
}

static bool queue_init(struct queue *queue, int id)
{
    queue->submissions_phys = pmm_alloc();
    queue->completions_phys = pmm_alloc();
    if (!queue->submissions_phys || !queue->completions_phys)
        return false;
    queue->submissions = phys_to_virt(queue->submissions_phys);
    queue->completions = phys_to_virt(queue->completions_phys);
    queue->id = id;
    queue->tail = 0;
    queue->head = 0;
    queue->phase = 1;
    return true;
}

static void doorbell(struct nvme *nvme, int queue, bool completion, uint32_t value)
{
    reg_write(nvme, 0x1000 + (uint32_t)((2 * queue + completion) * nvme->stride), value);
}

static bool submit(struct nvme *nvme, struct queue *queue, const uint32_t command[16])
{
    uint32_t *slot = queue->submissions + queue->tail * 16;
    memcpy(slot, command, 64);
    uint16_t id = nvme->next_id++;
    slot[0] = (slot[0] & 0xffff) | (uint32_t)id << 16;
    queue->tail = (queue->tail + 1) % QUEUE_SIZE;
    __sync_synchronize();
    doorbell(nvme, queue->id, false, queue->tail);
    for (int i = 0; i < 20000000; i++) {
        volatile uint32_t *entry = queue->completions + queue->head * 4;
        uint32_t status = entry[3];
        if ((status >> 16 & 1) != queue->phase)
            continue;
        queue->head = (queue->head + 1) % QUEUE_SIZE;
        if (!queue->head)
            queue->phase ^= 1;
        doorbell(nvme, queue->id, true, queue->head);
        return (status >> 17 & 0x7fff) == 0;
    }
    return false;
}

static bool admin(struct nvme *nvme, uint8_t opcode, uint32_t nsid, uint64_t prp, uint32_t cdw10, uint32_t cdw11)
{
    uint32_t command[16] = { opcode, nsid };
    command[6] = (uint32_t)prp;
    command[7] = (uint32_t)(prp >> 32);
    command[10] = cdw10;
    command[11] = cdw11;
    return submit(nvme, &nvme->admin, command);
}

static bool transfer(struct nvme *nvme, uint8_t opcode, uint64_t lba, uint32_t count)
{
    uint32_t command[16] = { opcode, 1 };
    command[6] = (uint32_t)nvme->buffer_phys;
    command[7] = (uint32_t)(nvme->buffer_phys >> 32);
    if (count * nvme->block.sector_size > PAGE_SIZE) {
        uint64_t second = nvme->buffer_phys + PAGE_SIZE;
        command[8] = (uint32_t)second;
        command[9] = (uint32_t)(second >> 32);
    }
    command[10] = (uint32_t)lba;
    command[11] = (uint32_t)(lba >> 32);
    command[12] = count - 1;
    return submit(nvme, &nvme->io, command);
}

static uint32_t chunk_sectors(struct nvme *nvme)
{
    return 2 * PAGE_SIZE / nvme->block.sector_size;
}

static bool nvme_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buffer)
{
    struct nvme *nvme = dev->driver;
    while (count) {
        uint32_t chunk = count < chunk_sectors(nvme) ? count : chunk_sectors(nvme);
        if (!transfer(nvme, IO_READ, lba, chunk))
            return false;
        memcpy(buffer, nvme->buffer, chunk * dev->sector_size);
        buffer = (uint8_t *)buffer + chunk * dev->sector_size;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

static bool nvme_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buffer)
{
    struct nvme *nvme = dev->driver;
    while (count) {
        uint32_t chunk = count < chunk_sectors(nvme) ? count : chunk_sectors(nvme);
        memcpy(nvme->buffer, buffer, chunk * dev->sector_size);
        if (!transfer(nvme, IO_WRITE, lba, chunk))
            return false;
        buffer = (const uint8_t *)buffer + chunk * dev->sector_size;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

static bool wait_ready(struct nvme *nvme, bool ready)
{
    for (int i = 0; i < 5000; i++) {
        if ((reg_read(nvme, REG_CSTS) & 1) == ready)
            return true;
        for (int j = 0; j < 1000; j++)
            inb(0x80);
    }
    return false;
}

static bool enable(struct nvme *nvme)
{
    reg_write(nvme, REG_CC, reg_read(nvme, REG_CC) & ~1u);
    if (!wait_ready(nvme, false) || !queue_init(&nvme->admin, 0) || !queue_init(&nvme->io, 1))
        return false;
    reg_write(nvme, REG_AQA, (QUEUE_SIZE - 1) | (QUEUE_SIZE - 1) << 16);
    reg_write64(nvme, REG_ASQ, nvme->admin.submissions_phys);
    reg_write64(nvme, REG_ACQ, nvme->admin.completions_phys);
    reg_write(nvme, REG_CC, 1 | 6u << 16 | 4u << 20);
    return wait_ready(nvme, true);
}

static bool identify_namespace(struct nvme *nvme)
{
    if (!admin(nvme, ADMIN_IDENTIFY, 1, nvme->buffer_phys, 0, 0))
        return false;
    const uint8_t *data = nvme->buffer;
    uint64_t sectors = 0;
    memcpy(&sectors, data, 8);
    int format_index = data[26] & 0xf;
    uint32_t format_entry;
    memcpy(&format_entry, data + 128 + format_index * 4, 4);
    nvme->block.sectors = sectors;
    nvme->block.sector_size = 1u << ((format_entry >> 16) & 0xff);
    return sectors && nvme->block.sector_size >= 512 && nvme->block.sector_size <= PAGE_SIZE;
}

static void init_controller(struct pci_device *pci)
{
    struct nvme *nvme = &controllers[controller_count];
    nvme->registers = pci_map_bar(pci, 0, 0x2000);
    uint32_t cap_high = reg_read(nvme, REG_CAP + 4);
    nvme->stride = 4 << (cap_high & 0xf);
    nvme->buffer_phys = pmm_alloc_contiguous(2);
    if (!nvme->buffer_phys)
        return;
    nvme->buffer = phys_to_virt(nvme->buffer_phys);
    if (!enable(nvme) ||
        !admin(nvme, ADMIN_CREATE_CQ, 0, nvme->io.completions_phys, 1 | (QUEUE_SIZE - 1) << 16, 1) ||
        !admin(nvme, ADMIN_CREATE_SQ, 0, nvme->io.submissions_phys, 1 | (QUEUE_SIZE - 1) << 16, 1 | 1u << 16) ||
        !identify_namespace(nvme)) {
        kprintf("nvme: controller %x:%x did not start\n", pci->vendor, pci->device);
        return;
    }
    nvme->block.read = nvme_read;
    nvme->block.write = nvme_write;
    nvme->block.driver = nvme;
    format(nvme->block.name, sizeof(nvme->block.name), "nvme%d", controller_count);
    controller_count++;
    block_register(&nvme->block);
}

void nvme_init(void)
{
    for (int i = 0; i < MAX_CONTROLLERS; i++) {
        struct pci_device *pci = pci_find_class(0x01, 0x08, 0x02, i);
        if (!pci)
            return;
        init_controller(pci);
    }
}
