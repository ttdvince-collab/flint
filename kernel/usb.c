#include "kernel.h"

#define MAX_CONTROLLERS 4
#define MAX_HID 16
#define MAX_SLOTS 64
#define MAX_HUB_DEPTH 5
#define RING_TRBS 256
#define EVENT_TRBS 256

#define TRB_NORMAL 1
#define TRB_SETUP 2
#define TRB_DATA 3
#define TRB_STATUS 4
#define TRB_LINK 6
#define TRB_ENABLE_SLOT 9
#define TRB_DISABLE_SLOT 10
#define TRB_ADDRESS_DEVICE 11
#define TRB_CONFIGURE_ENDPOINT 12
#define TRB_EVALUATE_CONTEXT 13
#define TRB_TRANSFER_EVENT 32
#define TRB_COMMAND_COMPLETION 33
#define TRB_PORT_CHANGE 34

#define TRB_CYCLE 1u
#define TRB_TOGGLE 2u
#define TRB_IOC (1u << 5)
#define TRB_IDT (1u << 6)
#define TRB_DIR_IN (1u << 16)

#define CC_SUCCESS 1
#define CC_SHORT_PACKET 13

#define PORT_CCS (1u << 0)
#define PORT_PED (1u << 1)
#define PORT_PR (1u << 4)
#define PORT_PP (1u << 9)
#define PORT_CHANGES (0x7fu << 17)
#define PORT_CSC (1u << 17)
#define PORT_PRC (1u << 21)

#define SPEED_FULL 1
#define SPEED_LOW 2
#define SPEED_HIGH 3

#define MAX_STORAGE 2
#define STORAGE_PAGES 16
#define TRB_ISP (1u << 2)

#define HID_KEYBOARD 1
#define HID_MOUSE 2

struct trb {
    uint64_t param;
    uint32_t status;
    uint32_t control;
};

struct ring {
    volatile struct trb *trbs;
    uint64_t phys;
    unsigned index;
    uint32_t cycle;
};

struct xhci {
    volatile uint8_t *cap;
    volatile uint8_t *op;
    volatile uint8_t *runtime;
    volatile uint32_t *doorbells;
    int ports;
    int slots;
    int context_size;
    volatile uint64_t *dcbaa;
    struct ring commands;
    volatile struct trb *events;
    uint64_t events_phys;
    unsigned event_index;
    uint32_t event_cycle;
    uint64_t pending_ports;
};

struct hid {
    struct xhci *hc;
    int slot;
    int dci;
    int kind;
    int port;
    int interface;
    struct ring ring;
    uint8_t *buffer;
    uint64_t buffer_phys;
    int length;
    uint8_t previous[8];
};

struct interface_info {
    int number;
    int kind;
    int endpoint;
    int max_packet;
    int interval;
};

static struct xhci controllers[MAX_CONTROLLERS];
static int controller_count;
static struct hid hids[MAX_HID];
static struct slot_record {
    struct xhci *hc;
    int slot;
    int root_port;
} slot_records[MAX_SLOTS];
static int slot_record_count;
static int hid_count;
static bool caps_lock;
static int repeat_key;
static uint64_t repeat_at;

static const char usage_normal[] = "abcdefghijklmnopqrstuvwxyz1234567890\n\x1b\b\t -=[]\\\\;'`,./";
static const char usage_shifted[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\x1b\b\t _+{}||:\"~<>?";
static const char keypad[] = "/*-+\n1234567890.";

static void delay_ms(int ms)
{
    for (int i = 0; i < ms * 1000; i++)
        inb(0x80);
}

static void put32le(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static uint32_t read32(volatile uint8_t *base, uint32_t offset)
{
    return *(volatile uint32_t *)(base + offset);
}

static void write32(volatile uint8_t *base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(base + offset) = value;
}

static void write64(volatile uint8_t *base, uint32_t offset, uint64_t value)
{
    write32(base, offset, (uint32_t)value);
    write32(base, offset + 4, (uint32_t)(value >> 32));
}

static uint64_t alloc_page(void **virt)
{
    uint64_t phys = pmm_alloc();
    if (!phys)
        panic("usb: out of memory");
    *virt = phys_to_virt(phys);
    return phys;
}

static void ring_init(struct ring *ring)
{
    void *virt;
    ring->phys = alloc_page(&virt);
    ring->trbs = virt;
    ring->index = 0;
    ring->cycle = 1;
}

static uint64_t ring_push(struct ring *ring, uint64_t param, uint32_t status, uint32_t control)
{
    volatile struct trb *trb = &ring->trbs[ring->index];
    uint64_t address = ring->phys + ring->index * sizeof(struct trb);
    trb->param = param;
    trb->status = status;
    __sync_synchronize();
    trb->control = control | ring->cycle;
    if (++ring->index == RING_TRBS - 1) {
        volatile struct trb *link = &ring->trbs[RING_TRBS - 1];
        link->param = ring->phys;
        link->status = 0;
        __sync_synchronize();
        link->control = TRB_LINK << 10 | TRB_TOGGLE | ring->cycle;
        ring->cycle ^= 1;
        ring->index = 0;
    }
    return address;
}

static void ring_doorbell(struct xhci *hc, int slot, uint32_t target)
{
    __sync_synchronize();
    hc->doorbells[slot] = target;
}

static uint32_t trb_type(const struct trb *trb)
{
    return (trb->control >> 10) & 0x3f;
}

static uint32_t completion_code(const struct trb *trb)
{
    return trb->status >> 24;
}

static bool next_event(struct xhci *hc, struct trb *out)
{
    volatile struct trb *event = &hc->events[hc->event_index];
    if ((event->control & TRB_CYCLE) != hc->event_cycle)
        return false;
    out->param = event->param;
    out->status = event->status;
    out->control = event->control;
    if (++hc->event_index == EVENT_TRBS) {
        hc->event_index = 0;
        hc->event_cycle ^= 1;
    }
    write64(hc->runtime, 0x38, (hc->events_phys + hc->event_index * sizeof(struct trb)) | 8);
    return true;
}

static int key_from_usage(int usage, bool shift)
{
    if (usage >= 0x04 && usage <= 0x38) {
        char c = shift ? usage_shifted[usage - 0x04] : usage_normal[usage - 0x04];
        if (caps_lock && c >= 'a' && c <= 'z')
            c -= 32;
        else if (caps_lock && c >= 'A' && c <= 'Z')
            c += 32;
        return (unsigned char)c;
    }
    if (usage >= 0x54 && usage <= 0x63)
        return keypad[usage - 0x54];
    switch (usage) {
    case 0x4a:
        return KEY_HOME;
    case 0x4b:
        return KEY_PAGE_UP;
    case 0x4c:
        return KEY_DELETE;
    case 0x4d:
        return KEY_END;
    case 0x4e:
        return KEY_PAGE_DOWN;
    case 0x4f:
        return KEY_RIGHT;
    case 0x50:
        return KEY_LEFT;
    case 0x51:
        return KEY_DOWN;
    case 0x52:
        return KEY_UP;
    default:
        return 0;
    }
}

static bool report_has(const uint8_t *report, int usage)
{
    for (int i = 2; i < 8; i++)
        if (report[i] == usage)
            return true;
    return false;
}

static void keyboard_report(struct hid *hid, const uint8_t *report, int length)
{
    if (length < 8 || report[2] == 1)
        return;
    bool shift = report[0] & 0x22;
    for (int i = 2; i < 8; i++) {
        int usage = report[i];
        if (usage < 4 || report_has(hid->previous, usage))
            continue;
        if (usage == 0x39) {
            caps_lock = !caps_lock;
            continue;
        }
        int key = key_from_usage(usage, shift);
        if (!key)
            continue;
        input_push((struct flint_event){ .type = EVENT_KEY, .key = key });
        repeat_key = key;
        repeat_at = timer_ticks() + TIMER_HZ / 2;
    }
    if (repeat_key && !report[2])
        repeat_key = 0;
    memcpy(hid->previous, report, 8);
    entropy_add(report[2] | (uint64_t)report[0] << 8);
}

static void mouse_report(const uint8_t *report, int length)
{
    if (length < 3)
        return;
    int wheel = length >= 4 ? -(int8_t)report[3] : 0;
    input_push((struct flint_event){ .type = EVENT_MOUSE,
                                     .dx = (int8_t)report[1],
                                     .dy = (int8_t)report[2],
                                     .buttons = report[0] & 7,
                                     .wheel = wheel });
    entropy_add(report[1] | (uint64_t)report[2] << 8);
}

static void hid_queue(struct hid *hid)
{
    ring_push(&hid->ring, hid->buffer_phys, (uint32_t)hid->length, TRB_NORMAL << 10 | TRB_IOC);
    ring_doorbell(hid->hc, hid->slot, (uint32_t)hid->dci);
}

static bool net_transfer_event(struct xhci *hc, const struct trb *event);

static void transfer_event(struct xhci *hc, const struct trb *event)
{
    if (net_transfer_event(hc, event))
        return;
    int slot = (int)(event->control >> 24);
    int dci = (int)((event->control >> 16) & 0x1f);
    for (int i = 0; i < hid_count; i++) {
        struct hid *hid = &hids[i];
        if (hid->hc != hc || hid->slot != slot || hid->dci != dci)
            continue;
        uint32_t code = completion_code(event);
        if (code == CC_SUCCESS || code == CC_SHORT_PACKET) {
            int received = hid->length - (int)(event->status & 0xffffff);
            if (hid->kind == HID_KEYBOARD)
                keyboard_report(hid, hid->buffer, received);
            else
                mouse_report(hid->buffer, received);
        }
        hid_queue(hid);
        return;
    }
}

static void dispatch_event(struct xhci *hc, const struct trb *event)
{
    uint32_t type = trb_type(event);
    if (type == TRB_TRANSFER_EVENT)
        transfer_event(hc, event);
    else if (type == TRB_PORT_CHANGE)
        hc->pending_ports |= 1ULL << ((event->param >> 24) & 0x3f);
}

static bool wait_event(struct xhci *hc, uint32_t type, uint64_t key, int slot, struct trb *result)
{
    for (int spin = 0; spin < 1000000; spin++) {
        struct trb event;
        if (!next_event(hc, &event)) {
            inb(0x80);
            continue;
        }
        bool match = trb_type(&event) == type &&
                     (type == TRB_COMMAND_COMPLETION ? event.param == key
                                                     : (int)(event.control >> 24) == slot &&
                                                           ((event.control >> 16) & 0x1f) == key);
        if (match) {
            *result = event;
            return true;
        }
        dispatch_event(hc, &event);
    }
    return false;
}

static int run_command(struct xhci *hc, uint64_t param, uint32_t control)
{
    uint64_t address = ring_push(&hc->commands, param, 0, control);
    ring_doorbell(hc, 0, 0);
    struct trb event;
    if (!wait_event(hc, TRB_COMMAND_COMPLETION, address, 0, &event) || completion_code(&event) != CC_SUCCESS)
        return -1;
    return (int)(event.control >> 24);
}

struct device {
    struct xhci *hc;
    int slot;
    int port;
    int speed;
    int route;
    int depth;
    int tt_slot;
    int tt_port;
    char name[16];
    struct ring control;
    uint8_t *input;
    uint64_t input_phys;
    uint8_t *data;
    uint64_t data_phys;
};

static uint32_t *context(struct xhci *hc, uint8_t *base, int index)
{
    return (uint32_t *)(base + index * hc->context_size);
}

static bool control_transfer(struct device *dev, uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                             uint16_t length)
{
    uint64_t setup = type | (uint64_t)request << 8 | (uint64_t)value << 16 | (uint64_t)index << 32 |
                     (uint64_t)length << 48;
    bool in = type & 0x80;
    uint32_t transfer_type = length ? (in ? 3u : 2u) : 0u;
    ring_push(&dev->control, setup, 8, TRB_SETUP << 10 | TRB_IDT | transfer_type << 16);
    if (length)
        ring_push(&dev->control, dev->data_phys, length, TRB_DATA << 10 | (in ? TRB_DIR_IN : 0));
    ring_push(&dev->control, 0, 0, TRB_STATUS << 10 | TRB_IOC | (length && in ? 0 : TRB_DIR_IN));
    ring_doorbell(dev->hc, dev->slot, 1);
    struct trb event;
    if (!wait_event(dev->hc, TRB_TRANSFER_EVENT, 1, dev->slot, &event))
        return false;
    uint32_t code = completion_code(&event);
    return code == CC_SUCCESS || code == CC_SHORT_PACKET;
}

static int default_packet_size(int speed)
{
    switch (speed) {
    case SPEED_FULL:
    case SPEED_LOW:
        return 8;
    case SPEED_HIGH:
        return 64;
    default:
        return 512;
    }
}

static bool address_device(struct device *dev)
{
    struct xhci *hc = dev->hc;
    void *virt;
    uint64_t output = alloc_page(&virt);
    hc->dcbaa[dev->slot] = output;
    dev->input_phys = alloc_page(&virt);
    dev->input = virt;
    dev->data_phys = alloc_page(&virt);
    dev->data = virt;
    ring_init(&dev->control);
    context(hc, dev->input, 0)[1] = 3;
    uint32_t *slot = context(hc, dev->input, 1);
    slot[0] = (uint32_t)dev->route | (uint32_t)dev->speed << 20 | 1u << 27;
    slot[1] = (uint32_t)dev->port << 16;
    slot[2] = (uint32_t)dev->tt_slot | (uint32_t)dev->tt_port << 8;
    uint32_t *ep0 = context(hc, dev->input, 2);
    ep0[1] = 3u << 1 | 4u << 3 | (uint32_t)default_packet_size(dev->speed) << 16;
    ep0[2] = (uint32_t)dev->control.phys | 1;
    ep0[3] = (uint32_t)(dev->control.phys >> 32);
    ep0[4] = 8;
    return run_command(hc, dev->input_phys, TRB_ADDRESS_DEVICE << 10 | (uint32_t)dev->slot << 24) >= 0;
}

static void fix_packet_size(struct device *dev)
{
    int size = dev->data[7];
    if (dev->speed > SPEED_HIGH)
        size = 1 << size;
    if (!size || size == default_packet_size(dev->speed))
        return;
    struct xhci *hc = dev->hc;
    uint32_t *control = context(hc, dev->input, 0);
    control[0] = 0;
    control[1] = 2;
    uint32_t *ep0 = context(hc, dev->input, 2);
    ep0[1] = (ep0[1] & 0xffff) | (uint32_t)size << 16;
    run_command(hc, dev->input_phys, TRB_EVALUATE_CONTEXT << 10 | (uint32_t)dev->slot << 24);
}

static int xhci_interval(int speed, int interval)
{
    if (speed == SPEED_FULL || speed == SPEED_LOW) {
        int exponent = 3;
        while (exponent < 10 && (1 << (exponent + 1)) <= interval * 8)
            exponent++;
        return exponent;
    }
    int exponent = interval - 1;
    return exponent < 0 ? 0 : exponent > 15 ? 15 : exponent;
}

static int parse_interfaces(const uint8_t *config, int total, struct interface_info *out, int max)
{
    int count = 0;
    struct interface_info *current = 0;
    for (int offset = 0; offset + 2 <= total && config[offset] >= 2; offset += config[offset]) {
        const uint8_t *desc = config + offset;
        if (desc[1] == 4) {
            current = 0;
            if (count < max && desc[5] == 3 && desc[6] == 1 && (desc[7] == 1 || desc[7] == 2)) {
                current = &out[count++];
                *current = (struct interface_info){ .number = desc[2], .kind = desc[7] };
            }
        } else if (desc[1] == 5 && current && !current->endpoint && (desc[2] & 0x80) && (desc[3] & 3) == 3) {
            current->endpoint = desc[2] & 0x0f;
            current->max_packet = (desc[4] | desc[5] << 8) & 0x7ff;
            current->interval = desc[6];
        }
    }
    return count;
}

static void add_hid(struct device *dev, const struct interface_info *info)
{
    struct hid *hid = &hids[hid_count++];
    *hid = (struct hid){ .hc = dev->hc, .slot = dev->slot, .dci = info->endpoint * 2 + 1, .kind = info->kind,
                         .port = dev->port, .interface = info->number };
    ring_init(&hid->ring);
    void *virt;
    hid->buffer_phys = alloc_page(&virt);
    hid->buffer = virt;
    hid->length = info->max_packet < 64 ? info->max_packet : 64;
    uint32_t *ep = context(dev->hc, dev->input, hid->dci + 1);
    memset(ep, 0, (size_t)dev->hc->context_size);
    ep[0] = (uint32_t)xhci_interval(dev->speed, info->interval) << 16;
    ep[1] = 3u << 1 | 7u << 3 | (uint32_t)info->max_packet << 16;
    ep[2] = (uint32_t)hid->ring.phys | 1;
    ep[3] = (uint32_t)(hid->ring.phys >> 32);
    ep[4] = 8 | (uint32_t)info->max_packet << 16;
}

static bool configure_hids(struct device *dev, struct interface_info *interfaces, int count, int config_value)
{
    struct xhci *hc = dev->hc;
    uint32_t *control = context(hc, dev->input, 0);
    control[0] = 0;
    control[1] = 1;
    int first = hid_count;
    int last_dci = 1;
    for (int i = 0; i < count && hid_count < MAX_HID; i++) {
        if (!interfaces[i].endpoint)
            continue;
        add_hid(dev, &interfaces[i]);
        int dci = interfaces[i].endpoint * 2 + 1;
        control[1] |= 1u << dci;
        if (dci > last_dci)
            last_dci = dci;
    }
    uint32_t *slot = context(hc, dev->input, 1);
    slot[0] = (slot[0] & ~(0x1fu << 27)) | (uint32_t)last_dci << 27;
    if (run_command(hc, dev->input_phys, TRB_CONFIGURE_ENDPOINT << 10 | (uint32_t)dev->slot << 24) < 0 ||
        !control_transfer(dev, 0x00, 9, (uint16_t)config_value, 0, 0)) {
        hid_count = first;
        return false;
    }
    for (int i = first; i < hid_count; i++) {
        control_transfer(dev, 0x21, 0x0b, 0, (uint16_t)hids[i].interface, 0);
        control_transfer(dev, 0x21, 0x0a, 0, (uint16_t)hids[i].interface, 0);
        hid_queue(&hids[i]);
        device_add("usb %s: %s", dev->name, hids[i].kind == HID_KEYBOARD ? "keyboard" : "mouse");
        kprintf("usb: %s on port %s\n", hids[i].kind == HID_KEYBOARD ? "keyboard" : "mouse", dev->name);
    }
    return true;
}

static void setup_device(struct device *dev);

struct storage_info {
    int interface;
    int in_endpoint;
    int out_endpoint;
    int in_packet;
    int out_packet;
};

struct usb_storage {
    struct block_device block;
    struct device dev;
    struct ring in_ring;
    struct ring out_ring;
    int in_dci;
    int out_dci;
    uint8_t *command;
    uint64_t command_phys;
    uint8_t *buffer;
    uint64_t buffer_phys;
    uint32_t tag;
};

static struct usb_storage storages[MAX_STORAGE];
static int storage_count;

static bool parse_storage(const uint8_t *config, int total, struct storage_info *out)
{
    bool inside = false;
    memset(out, 0, sizeof(*out));
    for (int offset = 0; offset + 2 <= total && config[offset] >= 2; offset += config[offset]) {
        const uint8_t *desc = config + offset;
        if (desc[1] == 4) {
            if (out->in_endpoint && out->out_endpoint)
                return true;
            inside = desc[5] == 8 && desc[6] == 6 && desc[7] == 0x50;
            out->interface = desc[2];
        } else if (desc[1] == 5 && inside && (desc[3] & 3) == 2) {
            int packet = (desc[4] | desc[5] << 8) & 0x7ff;
            if (desc[2] & 0x80) {
                out->in_endpoint = desc[2] & 0x0f;
                out->in_packet = packet;
            } else {
                out->out_endpoint = desc[2] & 0x0f;
                out->out_packet = packet;
            }
        }
    }
    return out->in_endpoint && out->out_endpoint;
}

static void bulk_context(struct device *dev, int dci, int type, int packet, struct ring *ring)
{
    ring_init(ring);
    uint32_t *ep = context(dev->hc, dev->input, dci + 1);
    memset(ep, 0, (size_t)dev->hc->context_size);
    ep[1] = 3u << 1 | (uint32_t)type << 3 | (uint32_t)packet << 16;
    ep[2] = (uint32_t)ring->phys | 1;
    ep[3] = (uint32_t)(ring->phys >> 32);
    ep[4] = 3072;
}

static bool bulk(struct usb_storage *storage, bool in, uint64_t phys, uint32_t length)
{
    struct ring *ring = in ? &storage->in_ring : &storage->out_ring;
    int dci = in ? storage->in_dci : storage->out_dci;
    ring_push(ring, phys, length, TRB_NORMAL << 10 | TRB_IOC | TRB_ISP);
    ring_doorbell(storage->dev.hc, storage->dev.slot, (uint32_t)dci);
    struct trb event;
    if (!wait_event(storage->dev.hc, TRB_TRANSFER_EVENT, (uint64_t)dci, storage->dev.slot, &event))
        return false;
    uint32_t code = completion_code(&event);
    return code == CC_SUCCESS || code == CC_SHORT_PACKET;
}

static bool scsi(struct usb_storage *storage, const uint8_t *cdb, int cdb_length, uint32_t data_length, bool in)
{
    uint8_t *cbw = storage->command;
    memset(cbw, 0, 31);
    put32le(cbw, 0x43425355);
    put32le(cbw + 4, ++storage->tag);
    put32le(cbw + 8, data_length);
    cbw[12] = in ? 0x80 : 0;
    cbw[14] = (uint8_t)cdb_length;
    memcpy(cbw + 15, cdb, (size_t)cdb_length);
    if (!bulk(storage, false, storage->command_phys, 31))
        return false;
    if (data_length && !bulk(storage, in, storage->buffer_phys, data_length))
        return false;
    uint8_t *csw = storage->command + 64;
    memset(csw, 0, 13);
    if (!bulk(storage, true, storage->command_phys + 64, 13))
        return false;
    return csw[0] == 'U' && csw[1] == 'S' && csw[2] == 'B' && csw[3] == 'S' && csw[12] == 0;
}

static uint32_t get32be(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool storage_io(struct usb_storage *storage, uint8_t opcode, uint64_t lba, uint32_t count)
{
    uint8_t cdb[10] = { opcode, 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8), (uint8_t)lba,
                        0, (uint8_t)(count >> 8), (uint8_t)count, 0 };
    return scsi(storage, cdb, 10, count * storage->block.sector_size, opcode == 0x28);
}

static uint32_t storage_chunk(struct usb_storage *storage)
{
    return STORAGE_PAGES * PAGE_SIZE / storage->block.sector_size;
}

static bool storage_read(struct block_device *block, uint64_t lba, uint32_t count, void *buffer)
{
    struct usb_storage *storage = block->driver;
    while (count) {
        uint32_t chunk = count < storage_chunk(storage) ? count : storage_chunk(storage);
        if (!storage_io(storage, 0x28, lba, chunk))
            return false;
        memcpy(buffer, storage->buffer, chunk * block->sector_size);
        buffer = (uint8_t *)buffer + chunk * block->sector_size;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

static bool storage_write(struct block_device *block, uint64_t lba, uint32_t count, const void *buffer)
{
    struct usb_storage *storage = block->driver;
    while (count) {
        uint32_t chunk = count < storage_chunk(storage) ? count : storage_chunk(storage);
        memcpy(storage->buffer, buffer, chunk * block->sector_size);
        if (!storage_io(storage, 0x2a, lba, chunk))
            return false;
        buffer = (const uint8_t *)buffer + chunk * block->sector_size;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

static bool storage_ready(struct usb_storage *storage)
{
    static const uint8_t test_unit_ready[6] = { 0 };
    static const uint8_t request_sense[6] = { 0x03, 0, 0, 0, 18, 0 };
    for (int attempt = 0; attempt < 10; attempt++) {
        if (scsi(storage, test_unit_ready, 6, 0, false))
            return true;
        scsi(storage, request_sense, 6, 18, true);
        delay_ms(100);
    }
    return false;
}

static void setup_storage(struct device *dev, const struct storage_info *info, int config_value)
{
    if (storage_count == MAX_STORAGE)
        return;
    struct usb_storage *storage = &storages[storage_count];
    memset(storage, 0, sizeof(*storage));
    storage->dev = *dev;
    struct device *copy = &storage->dev;
    storage->in_dci = info->in_endpoint * 2 + 1;
    storage->out_dci = info->out_endpoint * 2;
    uint32_t *control = context(dev->hc, copy->input, 0);
    control[0] = 0;
    control[1] = 1u | 1u << storage->in_dci | 1u << storage->out_dci;
    bulk_context(copy, storage->out_dci, 2, info->out_packet, &storage->out_ring);
    bulk_context(copy, storage->in_dci, 6, info->in_packet, &storage->in_ring);
    int last = storage->in_dci > storage->out_dci ? storage->in_dci : storage->out_dci;
    uint32_t *slot = context(dev->hc, copy->input, 1);
    slot[0] = (slot[0] & ~(0x1fu << 27)) | (uint32_t)last << 27;
    void *virt;
    storage->command_phys = alloc_page(&virt);
    storage->command = virt;
    storage->buffer_phys = pmm_alloc_contiguous(STORAGE_PAGES);
    if (!storage->buffer_phys ||
        run_command(dev->hc, copy->input_phys, TRB_CONFIGURE_ENDPOINT << 10 | (uint32_t)copy->slot << 24) < 0 ||
        !control_transfer(copy, 0x00, 9, (uint16_t)config_value, 0, 0) || !storage_ready(storage))
        return;
    storage->buffer = phys_to_virt(storage->buffer_phys);
    static const uint8_t read_capacity[10] = { 0x25 };
    if (!scsi(storage, read_capacity, 10, 8, true))
        return;
    storage->block.sectors = (uint64_t)get32be(storage->buffer) + 1;
    storage->block.sector_size = get32be(storage->buffer + 4);
    if (storage->block.sector_size < 512 || storage->block.sector_size > PAGE_SIZE)
        return;
    storage->block.read = storage_read;
    storage->block.write = storage_write;
    storage->block.driver = storage;
    format(storage->block.name, sizeof(storage->block.name), "usb%d", storage_count);
    storage_count++;
    device_add("usb %s: storage, %s", dev->name, storage->block.name);
    block_register(&storage->block);
}

#define NET_RX_PAGES 8
#define NET_RX_BYTES (NET_RX_PAGES * PAGE_SIZE)
#define NET_TX_SLOTS 16
#define NET_QUEUE 48
#define NET_FRAME 1536
#define NET_ECM 1
#define NET_NCM 2
#define NET_RNDIS 3

struct net_info {
    int protocol;
    int control_interface;
    int data_interface;
    int data_alt;
    int mac_string;
    int in_endpoint;
    int out_endpoint;
    int in_packet;
    int out_packet;
};

struct usb_frame {
    uint16_t length;
    uint8_t data[NET_FRAME];
};

static struct usb_net {
    bool active;
    int protocol;
    struct device dev;
    struct ring in_ring;
    struct ring out_ring;
    int in_dci;
    int out_dci;
    int out_packet;
    uint8_t *rx;
    uint64_t rx_phys;
    uint8_t *tx[NET_TX_SLOTS];
    uint64_t tx_phys[NET_TX_SLOTS];
    int tx_next;
    uint8_t mac[6];
    uint16_t sequence;
    uint32_t request_id;
    int control_interface;
    struct usb_frame *queue;
    int head;
    int tail;
} usbnet;

static const char *const net_names[] = { "", "usb tethering (cdc ecm)", "usb tethering (cdc ncm)",
                                         "usb tethering (rndis)" };

static uint16_t get16le(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get32le(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool parse_net(const uint8_t *config, int total, struct net_info *out)
{
    memset(out, 0, sizeof(*out));
    int interface_class = 0, interface_sub = 0, interface_proto = 0, interface_number = -1, alt = 0;
    int in_ep = 0, out_ep = 0, in_packet = 0, out_packet = 0;
    for (int offset = 0; offset + 2 <= total && config[offset] >= 2; offset += config[offset]) {
        const uint8_t *desc = config + offset;
        if (desc[1] == 4) {
            if (out->protocol && interface_class == 0x0a && in_ep && out_ep && !out->in_endpoint) {
                out->data_interface = interface_number;
                out->data_alt = alt;
                out->in_endpoint = in_ep;
                out->out_endpoint = out_ep;
                out->in_packet = in_packet;
                out->out_packet = out_packet;
            }
            interface_number = desc[2];
            alt = desc[3];
            interface_class = desc[5];
            interface_sub = desc[6];
            interface_proto = desc[7];
            in_ep = out_ep = 0;
            int protocol = 0;
            if (interface_class == 2 && interface_sub == 6)
                protocol = NET_ECM;
            else if (interface_class == 2 && interface_sub == 0x0d)
                protocol = NET_NCM;
            else if ((interface_class == 2 && interface_sub == 2 && interface_proto == 0xff) ||
                     (interface_class == 0xe0 && interface_sub == 1 && interface_proto == 3) ||
                     (interface_class == 0xef && interface_sub == 4 && interface_proto == 1))
                protocol = NET_RNDIS;
            if (protocol && !out->protocol) {
                out->protocol = protocol;
                out->control_interface = interface_number;
            }
        } else if (desc[1] == 0x24 && desc[0] >= 4 && desc[2] == 0x0f && out->protocol && !out->mac_string) {
            out->mac_string = desc[3];
        } else if (desc[1] == 5 && (desc[3] & 3) == 2 && interface_class == 0x0a) {
            int packet = (desc[4] | desc[5] << 8) & 0x7ff;
            if (desc[2] & 0x80) {
                in_ep = desc[2] & 0x0f;
                in_packet = packet;
            } else {
                out_ep = desc[2] & 0x0f;
                out_packet = packet;
            }
        }
    }
    if (out->protocol && interface_class == 0x0a && in_ep && out_ep && !out->in_endpoint) {
        out->data_interface = interface_number;
        out->data_alt = alt;
        out->in_endpoint = in_ep;
        out->out_endpoint = out_ep;
        out->in_packet = in_packet;
        out->out_packet = out_packet;
    }
    return out->protocol && out->in_endpoint && out->out_endpoint;
}

static void net_queue_frame(const uint8_t *data, size_t length)
{
    if (!length || length > NET_FRAME || !usbnet.queue)
        return;
    int next = (usbnet.head + 1) % NET_QUEUE;
    if (next == usbnet.tail)
        return;
    usbnet.queue[usbnet.head].length = (uint16_t)length;
    memcpy(usbnet.queue[usbnet.head].data, data, length);
    usbnet.head = next;
}

static void net_parse_rx(const uint8_t *data, size_t length)
{
    if (usbnet.protocol == NET_ECM) {
        net_queue_frame(data, length);
    } else if (usbnet.protocol == NET_NCM) {
        if (length < 12 || get32le(data) != 0x484d434e)
            return;
        size_t ndp = get16le(data + 10);
        for (int hops = 0; ndp && ndp + 8 <= length && hops < 8; hops++) {
            uint32_t signature = get32le(data + ndp);
            if (signature != 0x304d434e && signature != 0x314d434e)
                return;
            size_t ndp_length = get16le(data + ndp + 4);
            size_t next = get16le(data + ndp + 6);
            for (size_t entry = ndp + 8; entry + 4 <= ndp + ndp_length && entry + 4 <= length; entry += 4) {
                size_t index = get16le(data + entry);
                size_t size = get16le(data + entry + 2);
                if (!index || !size)
                    break;
                if (index + size <= length)
                    net_queue_frame(data + index, size);
            }
            ndp = next;
        }
    } else if (usbnet.protocol == NET_RNDIS) {
        size_t offset = 0;
        while (offset + 44 <= length) {
            const uint8_t *message = data + offset;
            uint32_t type = get32le(message);
            uint32_t message_length = get32le(message + 4);
            if (type != 1 || message_length < 44 || offset + message_length > length)
                break;
            uint32_t data_offset = get32le(message + 8) + 8;
            uint32_t data_length = get32le(message + 12);
            if (data_offset + data_length <= message_length)
                net_queue_frame(message + data_offset, data_length);
            offset += message_length;
        }
    }
}

static void net_post_rx(void)
{
    ring_push(&usbnet.in_ring, usbnet.rx_phys, NET_RX_BYTES, TRB_NORMAL << 10 | TRB_IOC | TRB_ISP);
    ring_doorbell(usbnet.dev.hc, usbnet.dev.slot, (uint32_t)usbnet.in_dci);
}

static bool net_transfer_event(struct xhci *hc, const struct trb *event)
{
    if (!usbnet.active || usbnet.dev.hc != hc || (int)(event->control >> 24) != usbnet.dev.slot)
        return false;
    int dci = (int)((event->control >> 16) & 0x1f);
    if (dci == usbnet.out_dci)
        return true;
    if (dci != usbnet.in_dci)
        return false;
    uint32_t code = completion_code(event);
    if (code == CC_SUCCESS || code == CC_SHORT_PACKET) {
        size_t received = NET_RX_BYTES - (event->status & 0xffffff);
        net_parse_rx(usbnet.rx, received);
    }
    net_post_rx();
    return true;
}

static void put16le(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void usb_net_send(const void *frame, size_t length)
{
    if (!usbnet.active || length > NET_FRAME)
        return;
    int slot = usbnet.tx_next;
    usbnet.tx_next = (usbnet.tx_next + 1) % NET_TX_SLOTS;
    uint8_t *out = usbnet.tx[slot];
    size_t total;
    if (usbnet.protocol == NET_ECM) {
        memcpy(out, frame, length);
        total = length;
    } else if (usbnet.protocol == NET_NCM) {
        memset(out, 0, 32);
        put32le(out, 0x484d434e);
        put16le(out + 4, 12);
        put16le(out + 6, usbnet.sequence++);
        put16le(out + 10, 12);
        put32le(out + 12, 0x304d434e);
        put16le(out + 16, 16);
        put16le(out + 20, 32);
        put16le(out + 22, (uint16_t)length);
        memcpy(out + 32, frame, length);
        total = 32 + length;
        put16le(out + 8, (uint16_t)total);
    } else {
        memset(out, 0, 44);
        put32le(out, 1);
        put32le(out + 4, (uint32_t)(44 + length));
        put32le(out + 8, 36);
        put32le(out + 12, (uint32_t)length);
        memcpy(out + 44, frame, length);
        total = 44 + length;
    }
    if (usbnet.out_packet && total % (size_t)usbnet.out_packet == 0)
        out[total++] = 0;
    ring_push(&usbnet.out_ring, usbnet.tx_phys[slot], (uint32_t)total, TRB_NORMAL << 10 | TRB_IOC);
    ring_doorbell(usbnet.dev.hc, usbnet.dev.slot, (uint32_t)usbnet.out_dci);
}

static size_t usb_net_receive(void *buffer, size_t size)
{
    if (!usbnet.active || usbnet.head == usbnet.tail)
        return 0;
    struct usb_frame *frame = &usbnet.queue[usbnet.tail];
    size_t length = frame->length < size ? frame->length : size;
    memcpy(buffer, frame->data, length);
    usbnet.tail = (usbnet.tail + 1) % NET_QUEUE;
    return length;
}

static int hex_digit(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool read_mac_string(struct device *dev, int index, uint8_t mac[6])
{
    if (!index || !control_transfer(dev, 0x80, 6, (uint16_t)(0x0300 | index), 0x0409, 64))
        return false;
    int length = dev->data[0];
    if (length < 2 + 24)
        return false;
    for (int i = 0; i < 6; i++) {
        int high = hex_digit(dev->data[2 + i * 4]);
        int low = hex_digit(dev->data[2 + i * 4 + 2]);
        if (high < 0 || low < 0)
            return false;
        mac[i] = (uint8_t)(high << 4 | low);
    }
    return true;
}

static bool rndis_command(struct device *dev, int interface, const uint8_t *message, size_t length, uint32_t expect)
{
    memcpy(dev->data, message, length);
    if (!control_transfer(dev, 0x21, 0, 0, (uint16_t)interface, (uint16_t)length))
        return false;
    for (int attempt = 0; attempt < 50; attempt++) {
        memset(dev->data, 0, 64);
        if (control_transfer(dev, 0xa1, 1, 0, (uint16_t)interface, 1024) && get32le(dev->data) == expect)
            return get32le(dev->data + 12) == 0;
        delay_ms(10);
    }
    return false;
}

static bool rndis_start(struct device *dev, int interface, uint8_t mac[6])
{
    uint8_t message[40];
    memset(message, 0, sizeof(message));
    put32le(message, 2);
    put32le(message + 4, 24);
    put32le(message + 8, ++usbnet.request_id);
    put32le(message + 12, 1);
    put32le(message + 20, 0x4000);
    if (!rndis_command(dev, interface, message, 24, 0x80000002))
        return false;
    memset(message, 0, sizeof(message));
    put32le(message, 4);
    put32le(message + 4, 28);
    put32le(message + 8, ++usbnet.request_id);
    put32le(message + 12, 0x01010101);
    if (rndis_command(dev, interface, message, 28, 0x80000004)) {
        uint32_t info_length = get32le(dev->data + 16);
        uint32_t info_offset = get32le(dev->data + 20) + 8;
        if (info_length >= 6 && info_offset + 6 <= 1024)
            memcpy(mac, dev->data + info_offset, 6);
    }
    memset(message, 0, sizeof(message));
    put32le(message, 5);
    put32le(message + 4, 32);
    put32le(message + 8, ++usbnet.request_id);
    put32le(message + 12, 0x0001010e);
    put32le(message + 16, 4);
    put32le(message + 20, 20);
    put32le(message + 28, 0x0b);
    return rndis_command(dev, interface, message, 32, 0x80000005);
}

static void setup_net(struct device *dev, const struct net_info *info, int config_value)
{
    if (usbnet.active)
        return;
    struct usb_net *net = &usbnet;
    memset(net, 0, sizeof(*net));
    net->dev = *dev;
    struct device *copy = &net->dev;
    net->protocol = info->protocol;
    net->control_interface = info->control_interface;
    net->in_dci = info->in_endpoint * 2 + 1;
    net->out_dci = info->out_endpoint * 2;
    net->out_packet = info->out_packet;
    uint32_t *control = context(dev->hc, copy->input, 0);
    control[0] = 0;
    control[1] = 1u | 1u << net->in_dci | 1u << net->out_dci;
    bulk_context(copy, net->out_dci, 2, info->out_packet, &net->out_ring);
    bulk_context(copy, net->in_dci, 6, info->in_packet, &net->in_ring);
    int last = net->in_dci > net->out_dci ? net->in_dci : net->out_dci;
    uint32_t *slot = context(dev->hc, copy->input, 1);
    slot[0] = (slot[0] & ~(0x1fu << 27)) | (uint32_t)last << 27;
    net->rx_phys = pmm_alloc_contiguous(NET_RX_PAGES);
    net->queue = kzalloc(sizeof(struct usb_frame) * NET_QUEUE);
    for (int i = 0; i < NET_TX_SLOTS; i++) {
        void *virt;
        net->tx_phys[i] = alloc_page(&virt);
        net->tx[i] = virt;
    }
    if (!net->rx_phys || !net->queue ||
        run_command(dev->hc, copy->input_phys, TRB_CONFIGURE_ENDPOINT << 10 | (uint32_t)copy->slot << 24) < 0 ||
        !control_transfer(copy, 0x00, 9, (uint16_t)config_value, 0, 0)) {
        device_add("usb %s: tethering device did not start", dev->name);
        return;
    }
    net->rx = phys_to_virt(net->rx_phys);
    bool have_mac = read_mac_string(copy, info->mac_string, net->mac);
    if (net->protocol == NET_RNDIS) {
        if (!rndis_start(copy, info->control_interface, net->mac)) {
            device_add("usb %s: rndis phone did not answer", dev->name);
            return;
        }
        have_mac = net->mac[0] || net->mac[1] || net->mac[2] || net->mac[5];
    } else {
        if (net->protocol == NET_NCM && control_transfer(copy, 0xa1, 0x80, 0, (uint16_t)info->control_interface, 28)) {
            uint32_t in_max = get32le(copy->data + 4);
            if (in_max > NET_RX_BYTES) {
                put32le(copy->data, NET_RX_BYTES);
                control_transfer(copy, 0x21, 0x86, 0, (uint16_t)info->control_interface, 4);
            }
        }
        control_transfer(copy, 0x01, 11, 0, (uint16_t)info->data_interface, 0);
        if (!control_transfer(copy, 0x01, 11, (uint16_t)info->data_alt, (uint16_t)info->data_interface, 0)) {
            device_add("usb %s: tethering data interface did not open", dev->name);
            return;
        }
        control_transfer(copy, 0x21, 0x43, 0x0e, (uint16_t)info->control_interface, 0);
    }
    if (!have_mac) {
        uint64_t seed = timer_ticks() ^ (uint64_t)dev->slot << 20;
        net->mac[0] = 0x02;
        for (int i = 1; i < 6; i++)
            net->mac[i] = (uint8_t)(seed >> (i * 8)) ^ (uint8_t)(i * 37);
    }
    net->active = true;
    net_post_rx();
    device_add("usb %s: %s", dev->name, net_names[net->protocol]);
    static struct nic nic;
    nic.name = net_names[net->protocol];
    nic.send = usb_net_send;
    nic.receive = usb_net_receive;
    net_attach(&nic, net->mac);
}

static bool hub_port_status(struct device *hub, int port, uint16_t *status, uint16_t *change)
{
    if (!control_transfer(hub, 0xa3, 0, 0, (uint16_t)port, 4))
        return false;
    *status = (uint16_t)(hub->data[0] | hub->data[1] << 8);
    *change = (uint16_t)(hub->data[2] | hub->data[3] << 8);
    return true;
}

static void record_slot(struct device *dev)
{
    if (slot_record_count < MAX_SLOTS)
        slot_records[slot_record_count++] = (struct slot_record){ dev->hc, dev->slot, dev->port };
}

static void probe_hub_port(struct device *hub, int port)
{
    uint16_t status, change;
    if (!hub_port_status(hub, port, &status, &change) || !(status & 1))
        return;
    control_transfer(hub, 0x23, 3, 4, (uint16_t)port, 0);
    for (int i = 0; i < 500 && hub_port_status(hub, port, &status, &change) && !(change & 0x10); i++)
        delay_ms(1);
    control_transfer(hub, 0x23, 1, 20, (uint16_t)port, 0);
    control_transfer(hub, 0x23, 1, 16, (uint16_t)port, 0);
    delay_ms(10);
    if (!hub_port_status(hub, port, &status, &change) || !(status & 2))
        return;
    int speed = status & 0x200 ? SPEED_LOW : status & 0x400 ? SPEED_HIGH : SPEED_FULL;
    struct device child = { .hc = hub->hc, .port = hub->port, .speed = speed, .depth = hub->depth + 1,
                            .route = hub->route | (port < 15 ? port : 15) << (4 * hub->depth),
                            .tt_slot = hub->tt_slot, .tt_port = hub->tt_port };
    if (hub->speed == SPEED_HIGH && speed != SPEED_HIGH) {
        child.tt_slot = hub->slot;
        child.tt_port = port;
    }
    format(child.name, sizeof(child.name), "%s.%d", hub->name, port);
    child.slot = run_command(hub->hc, 0, TRB_ENABLE_SLOT << 10);
    if (child.slot <= 0 || child.slot > hub->hc->slots)
        return;
    record_slot(&child);
    setup_device(&child);
}

static void setup_hub(struct device *hub, int config_value)
{
    if (hub->speed > SPEED_HIGH) {
        device_add("usb %s: usb 3 hub, its devices appear on its usb 2 side", hub->name);
        return;
    }
    if (hub->depth >= MAX_HUB_DEPTH || !control_transfer(hub, 0xa0, 6, 0x2900, 0, 9))
        return;
    int ports = hub->data[2];
    int power_wait = hub->data[5] * 2;
    struct xhci *hc = hub->hc;
    uint32_t *control = context(hc, hub->input, 0);
    control[0] = 0;
    control[1] = 1;
    uint32_t *slot = context(hc, hub->input, 1);
    slot[0] |= 1u << 26;
    slot[1] = (slot[1] & 0x00ffffff) | (uint32_t)ports << 24;
    if (run_command(hc, hub->input_phys, TRB_CONFIGURE_ENDPOINT << 10 | (uint32_t)hub->slot << 24) < 0 ||
        !control_transfer(hub, 0x00, 9, (uint16_t)config_value, 0, 0))
        return;
    device_add("usb %s: hub with %d ports", hub->name, ports);
    kprintf("usb: hub with %d ports on port %s\n", ports, hub->name);
    for (int port = 1; port <= ports; port++)
        control_transfer(hub, 0x23, 3, 8, (uint16_t)port, 0);
    delay_ms(power_wait > 100 ? power_wait : 100);
    for (int port = 1; port <= ports; port++)
        probe_hub_port(hub, port);
}

static void setup_device(struct device *dev)
{
    if (!address_device(dev) || !control_transfer(dev, 0x80, 6, 0x0100, 0, 8))
        return;
    fix_packet_size(dev);
    if (!control_transfer(dev, 0x80, 6, 0x0100, 0, 18))
        return;
    int vendor = dev->data[8] | dev->data[9] << 8;
    int product = dev->data[10] | dev->data[11] << 8;
    int device_class = dev->data[4];
    if (!control_transfer(dev, 0x80, 6, 0x0200, 0, 9))
        return;
    int total = dev->data[2] | dev->data[3] << 8;
    if (total > PAGE_SIZE)
        total = PAGE_SIZE;
    if (!control_transfer(dev, 0x80, 6, 0x0200, 0, (uint16_t)total))
        return;
    if (device_class == 9 || (total > 14 && dev->data[9 + 5] == 9)) {
        setup_hub(dev, dev->data[5]);
        return;
    }
    struct storage_info storage;
    if (parse_storage(dev->data, total, &storage)) {
        setup_storage(dev, &storage, dev->data[5]);
        return;
    }
    struct net_info net;
    if (parse_net(dev->data, total, &net)) {
        setup_net(dev, &net, dev->data[5]);
        return;
    }
    struct interface_info interfaces[4];
    int count = parse_interfaces(dev->data, total, interfaces, 4);
    if (count && configure_hids(dev, interfaces, count, dev->data[5]))
        return;
    device_add("usb %s: %x:%x, no driver", dev->name, vendor, product);
}

static uint32_t port_offset(int port)
{
    return 0x400 + (uint32_t)(port - 1) * 0x10;
}

static void clear_changes(struct xhci *hc, int port)
{
    uint32_t status = read32(hc->op, port_offset(port));
    write32(hc->op, port_offset(port), (status & ~PORT_PED & ~PORT_CHANGES) | (status & PORT_CHANGES));
}

static bool reset_port(struct xhci *hc, int port)
{
    uint32_t offset = port_offset(port);
    uint32_t status = read32(hc->op, offset);
    if (status & PORT_PED)
        return true;
    write32(hc->op, offset, (status & ~(PORT_PED | PORT_CHANGES)) | PORT_PR);
    for (int i = 0; i < 500 && !(read32(hc->op, offset) & PORT_PRC); i++)
        delay_ms(1);
    clear_changes(hc, port);
    delay_ms(10);
    return read32(hc->op, offset) & PORT_PED;
}

static void probe_port(struct xhci *hc, int port)
{
    uint32_t offset = port_offset(port);
    uint32_t status = read32(hc->op, offset);
    clear_changes(hc, port);
    if (!(status & PORT_CCS) || !reset_port(hc, port))
        return;
    struct device dev = { .hc = hc, .port = port, .speed = (int)((read32(hc->op, offset) >> 10) & 0xf) };
    format(dev.name, sizeof(dev.name), "%d", port);
    dev.slot = run_command(hc, 0, TRB_ENABLE_SLOT << 10);
    if (dev.slot <= 0 || dev.slot > hc->slots)
        return;
    record_slot(&dev);
    setup_device(&dev);
}

static void take_ownership(struct xhci *hc)
{
    uint32_t offset = (read32(hc->cap, 0x10) >> 16) * 4;
    while (offset) {
        uint32_t value = read32(hc->cap, offset);
        if ((value & 0xff) == 1) {
            write32(hc->cap, offset, value | 1u << 24);
            for (int i = 0; i < 1000 && (read32(hc->cap, offset) & 1u << 16); i++)
                delay_ms(1);
            write32(hc->cap, offset + 4, 0xe0000000u);
            return;
        }
        uint32_t next = (value >> 8) & 0xff;
        offset = next ? offset + next * 4 : 0;
    }
}

static bool reset_controller(struct xhci *hc)
{
    write32(hc->op, 0, read32(hc->op, 0) & ~1u);
    for (int i = 0; i < 100 && !(read32(hc->op, 4) & 1); i++)
        delay_ms(1);
    write32(hc->op, 0, 2);
    for (int i = 0; i < 1000 && (read32(hc->op, 0) & 2 || read32(hc->op, 4) & (1u << 11)); i++)
        delay_ms(1);
    return !(read32(hc->op, 0) & 2) && !(read32(hc->op, 4) & (1u << 11));
}

static void setup_scratchpad(struct xhci *hc)
{
    uint32_t params = read32(hc->cap, 0x08);
    int count = (int)(((params >> 21) & 0x1f) << 5 | ((params >> 27) & 0x1f));
    if (!count)
        return;
    void *virt;
    uint64_t array = alloc_page(&virt);
    uint64_t *entries = virt;
    for (int i = 0; i < count && i < 512; i++)
        entries[i] = alloc_page(&virt);
    hc->dcbaa[0] = array;
}

static void setup_rings(struct xhci *hc)
{
    void *virt;
    uint64_t dcbaa = alloc_page(&virt);
    hc->dcbaa = virt;
    setup_scratchpad(hc);
    write32(hc->op, 0x38, (uint32_t)hc->slots);
    write64(hc->op, 0x30, dcbaa);
    ring_init(&hc->commands);
    write64(hc->op, 0x18, hc->commands.phys | 1);
    hc->events_phys = alloc_page(&virt);
    hc->events = virt;
    hc->event_cycle = 1;
    uint64_t table = alloc_page(&virt);
    uint64_t *segments = virt;
    segments[0] = hc->events_phys;
    segments[1] = EVENT_TRBS;
    write32(hc->runtime, 0x28, 1);
    write64(hc->runtime, 0x38, hc->events_phys);
    write64(hc->runtime, 0x30, table);
    write32(hc->op, 0, 1);
    for (int i = 0; i < 100 && (read32(hc->op, 4) & 1); i++)
        delay_ms(1);
}

static void power_ports(struct xhci *hc)
{
    bool waited = false;
    for (int port = 1; port <= hc->ports; port++) {
        uint32_t status = read32(hc->op, port_offset(port));
        if (status & PORT_PP)
            continue;
        write32(hc->op, port_offset(port), (status & ~PORT_PED & ~PORT_CHANGES) | PORT_PP);
        waited = true;
    }
    delay_ms(waited ? 100 : 20);
}

static void init_controller(struct pci_device *pci)
{
    struct xhci *hc = &controllers[controller_count];
    hc->cap = pci_map_bar(pci, 0, 0x10000);
    hc->op = hc->cap + (read32(hc->cap, 0) & 0xff);
    hc->runtime = hc->cap + (read32(hc->cap, 0x18) & ~0x1fu);
    hc->doorbells = (volatile uint32_t *)(hc->cap + (read32(hc->cap, 0x14) & ~0x3u));
    uint32_t params = read32(hc->cap, 0x04);
    hc->slots = params & 0xff;
    hc->ports = (int)(params >> 24);
    hc->context_size = read32(hc->cap, 0x10) & 4 ? 64 : 32;
    if (hc->slots > 64)
        hc->slots = 64;
    take_ownership(hc);
    if (!reset_controller(hc)) {
        kprintf("usb: controller %x:%x did not reset\n", pci->vendor, pci->device);
        return;
    }
    controller_count++;
    setup_rings(hc);
    power_ports(hc);
    kprintf("usb: xhci %x:%x with %d ports\n", pci->vendor, pci->device, hc->ports);
    for (int port = 1; port <= hc->ports; port++)
        probe_port(hc, port);
    hc->pending_ports = 0;
}

void usb_init(void)
{
    for (int i = 0; i < MAX_CONTROLLERS; i++) {
        struct pci_device *pci = pci_find_class(0x0c, 0x03, 0x30, i);
        if (!pci)
            break;
        init_controller(pci);
    }
    if (!controller_count)
        kprintf("usb: no xhci controller\n");
}

static void repeat_keys(void)
{
    if (!repeat_key || timer_ticks() < repeat_at)
        return;
    input_push((struct flint_event){ .type = EVENT_KEY, .key = repeat_key });
    repeat_at = timer_ticks() + TIMER_HZ / 30;
}

static void forget_port(struct xhci *hc, int port)
{
    int kept = 0;
    for (int i = 0; i < hid_count; i++)
        if (hids[i].hc != hc || hids[i].port != port)
            hids[kept++] = hids[i];
    hid_count = kept;
    kept = 0;
    bool removed = false;
    for (int i = 0; i < slot_record_count; i++) {
        struct slot_record *record = &slot_records[i];
        if (record->hc != hc || record->root_port != port) {
            slot_records[kept++] = *record;
            continue;
        }
        run_command(hc, 0, TRB_DISABLE_SLOT << 10 | (uint32_t)record->slot << 24);
        hc->dcbaa[record->slot] = 0;
        removed = true;
    }
    slot_record_count = kept;
    if (usbnet.active && usbnet.dev.hc == hc && usbnet.dev.port == port) {
        usbnet.active = false;
        net_detach();
    }
    device_remove_prefix("usb %d:", port);
    device_remove_prefix("usb %d.", port);
    if (removed)
        kprintf("usb: devices on port %d removed\n", port);
}

void usb_poll(void)
{
    for (int c = 0; c < controller_count; c++) {
        struct xhci *hc = &controllers[c];
        struct trb event;
        while (next_event(hc, &event))
            dispatch_event(hc, &event);
        while (hc->pending_ports) {
            int port = __builtin_ctzll(hc->pending_ports);
            hc->pending_ports &= ~(1ULL << port);
            if (port < 1 || port > hc->ports)
                continue;
            uint32_t status = read32(hc->op, port_offset(port));
            if (!(status & PORT_CSC)) {
                clear_changes(hc, port);
                continue;
            }
            forget_port(hc, port);
            if (status & PORT_CCS)
                probe_port(hc, port);
            else
                clear_changes(hc, port);
        }
    }
    repeat_keys();
}
