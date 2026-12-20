#include "kernel.h"

#define GCAP 0x00
#define GCTL 0x08
#define STATESTS 0x0e
#define ICOI 0x60
#define ICII 0x64
#define ICIS 0x68
#define STREAM_BASE 0x80
#define STREAM_SIZE 0x20
#define SD_CTL 0x00
#define SD_LPIB 0x04
#define SD_CBL 0x08
#define SD_LVI 0x0c
#define SD_FMT 0x12
#define SD_BDPL 0x18
#define SD_BDPU 0x1c
#define BUFFER_BYTES 65536
#define BUFFER_PAGES (BUFFER_BYTES / PAGE_SIZE)
#define BDL_ENTRIES 4
#define FORMAT_44K_16_STEREO 0x4011
#define STREAM_TAG 1

struct bdl_entry {
    uint64_t address;
    uint32_t length;
    uint32_t flags;
};

static volatile uint8_t *regs;
static volatile uint8_t *stream;
static uint8_t *buffer;
static int codec;
static bool present;
static bool running;
static uint64_t written;
static uint64_t played;
static uint32_t last_position;
static int function_group;

static uint8_t read8(volatile uint8_t *base, uint32_t offset)
{
    return *(volatile uint8_t *)(base + offset);
}

static void write8(volatile uint8_t *base, uint32_t offset, uint8_t value)
{
    *(volatile uint8_t *)(base + offset) = value;
}

static uint16_t read16(volatile uint8_t *base, uint32_t offset)
{
    return *(volatile uint16_t *)(base + offset);
}

static void write16(volatile uint8_t *base, uint32_t offset, uint16_t value)
{
    *(volatile uint16_t *)(base + offset) = value;
}

static uint32_t read32(volatile uint8_t *base, uint32_t offset)
{
    return *(volatile uint32_t *)(base + offset);
}

static void write32(volatile uint8_t *base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(base + offset) = value;
}

static void wait_ms(uint64_t ms)
{
    for (uint64_t i = 0; i < ms * 1000; i++)
        outb(0x80, 0);
}

static bool command(uint32_t verb, uint32_t *response)
{
    for (int i = 0; i < 1000 && (read16(regs, ICIS) & 1); i++)
        wait_ms(1);
    write16(regs, ICIS, 2);
    write32(regs, ICOI, verb);
    write16(regs, ICIS, 1);
    for (int i = 0; i < 100; i++) {
        uint16_t status = read16(regs, ICIS);
        if (!(status & 1) && (status & 2)) {
            if (response)
                *response = read32(regs, ICII);
            return true;
        }
        wait_ms(1);
    }
    return false;
}

static uint32_t verb12(int node, uint32_t verb, uint32_t data)
{
    uint32_t response = 0;
    command(((uint32_t)codec << 28) | ((uint32_t)node << 20) | (verb << 8) | data, &response);
    return response;
}

static uint32_t verb4(int node, uint32_t verb, uint32_t data)
{
    uint32_t response = 0;
    command(((uint32_t)codec << 28) | ((uint32_t)node << 20) | (verb << 16) | data, &response);
    return response;
}

static uint32_t parameter(int node, uint32_t id)
{
    return verb12(node, 0xf00, id);
}

static void unmute_output(int node)
{
    uint32_t caps = parameter(node, 0x12);
    if (!caps)
        caps = parameter(function_group, 0x12);
    uint32_t gain = caps & 0x7f;
    if (!gain)
        gain = (caps >> 8) & 0x7f;
    verb4(node, 0x3, 0xb000 | gain);
}

static void setup_widget(int node)
{
    uint32_t caps = parameter(node, 0x09);
    int type = (int)((caps >> 20) & 0xf);
    verb12(node, 0x705, 0);
    bool out_amp = caps & (1u << 2);
    if (type == 0) {
        verb12(node, 0x706, STREAM_TAG << 4);
        verb4(node, 0x2, FORMAT_44K_16_STEREO);
        if (out_amp)
            unmute_output(node);
    } else if (type == 2) {
        if (out_amp)
            unmute_output(node);
        int inputs = (int)(parameter(node, 0x0e) & 0x7f);
        for (int i = 0; i < inputs && i < 16; i++)
            verb4(node, 0x3, 0x7000 | ((uint32_t)i << 8));
    } else if (type == 4) {
        uint32_t pin = parameter(node, 0x0c);
        if (pin & (1u << 4)) {
            verb12(node, 0x707, 0xc0);
            verb12(node, 0x70c, 0x02);
            verb12(node, 0x701, 0);
            if (out_amp)
                unmute_output(node);
        }
    }
}

static bool setup_codec(void)
{
    uint32_t root = parameter(0, 0x04);
    int first = (int)((root >> 16) & 0xff);
    int count = (int)(root & 0xff);
    for (int group = first; group < first + count; group++) {
        if ((parameter(group, 0x05) & 0xff) != 0x01)
            continue;
        function_group = group;
        verb12(group, 0x705, 0);
        uint32_t widgets = parameter(group, 0x04);
        int start = (int)((widgets >> 16) & 0xff);
        int total = (int)(widgets & 0xff);
        for (int node = start; node < start + total; node++)
            setup_widget(node);
        return true;
    }
    return false;
}

static bool reset_controller(void)
{
    write32(regs, GCTL, read32(regs, GCTL) & ~1u);
    for (int i = 0; i < 100 && (read32(regs, GCTL) & 1); i++)
        wait_ms(1);
    write32(regs, GCTL, read32(regs, GCTL) | 1u);
    for (int i = 0; i < 100 && !(read32(regs, GCTL) & 1); i++)
        wait_ms(1);
    wait_ms(2);
    return read32(regs, GCTL) & 1;
}

static bool setup_stream(void)
{
    uint16_t caps = read16(regs, GCAP);
    int inputs = (caps >> 8) & 0xf;
    int outputs = (caps >> 12) & 0xf;
    if (!outputs)
        return false;
    stream = regs + STREAM_BASE + inputs * STREAM_SIZE;
    uint64_t bdl_phys = pmm_alloc();
    uint64_t buffer_phys = pmm_alloc_contiguous(BUFFER_PAGES);
    if (!bdl_phys || !buffer_phys)
        return false;
    buffer = phys_to_virt(buffer_phys);
    memset(buffer, 0, BUFFER_BYTES);
    struct bdl_entry *bdl = phys_to_virt(bdl_phys);
    for (int i = 0; i < BDL_ENTRIES; i++)
        bdl[i] = (struct bdl_entry){ buffer_phys + (uint64_t)i * (BUFFER_BYTES / BDL_ENTRIES), BUFFER_BYTES / BDL_ENTRIES, 0 };
    write8(stream, SD_CTL, 1);
    for (int i = 0; i < 100 && !(read8(stream, SD_CTL) & 1); i++)
        wait_ms(1);
    write8(stream, SD_CTL, 0);
    for (int i = 0; i < 100 && (read8(stream, SD_CTL) & 1); i++)
        wait_ms(1);
    write32(stream, SD_BDPL, (uint32_t)bdl_phys);
    write32(stream, SD_BDPU, (uint32_t)(bdl_phys >> 32));
    write32(stream, SD_CBL, BUFFER_BYTES);
    write16(stream, SD_LVI, BDL_ENTRIES - 1);
    write16(stream, SD_FMT, FORMAT_44K_16_STEREO);
    write8(stream, SD_CTL + 2, STREAM_TAG << 4);
    return true;
}

void hda_init(void)
{
    struct pci_device *pci = pci_find_class(0x04, 0x03, 0x00, 0);
    if (!pci)
        return;
    regs = pci_map_bar(pci, 0, 0x4000);
    if (!reset_controller()) {
        kprintf("audio: controller did not come out of reset\n");
        return;
    }
    wait_ms(10);
    uint16_t codecs = read16(regs, STATESTS);
    codec = -1;
    for (int i = 0; i < 15; i++) {
        if (codecs & (1u << i)) {
            codec = i;
            break;
        }
    }
    if (codec < 0 || !setup_codec() || !setup_stream()) {
        kprintf("audio: no usable codec\n");
        return;
    }
    present = true;
    device_add("audio: intel hd audio, codec %d", codec);
    kprintf("audio: intel hd audio ready, 44.1 kHz stereo\n");
}

static void update_position(void)
{
    if (!running)
        return;
    uint32_t position = read32(stream, SD_LPIB) % BUFFER_BYTES;
    uint32_t advance = (position + BUFFER_BYTES - last_position) % BUFFER_BYTES;
    last_position = position;
    played += advance;
    if (played > written)
        written = played;
}

static void start(void)
{
    if (running)
        return;
    last_position = read32(stream, SD_LPIB) % BUFFER_BYTES;
    write8(stream, SD_CTL, read8(stream, SD_CTL) | 2);
    running = true;
}

void hda_stop(void)
{
    if (!present)
        return;
    write8(stream, SD_CTL, read8(stream, SD_CTL) & ~2);
    running = false;
    memset(buffer, 0, BUFFER_BYTES);
    write8(stream, SD_CTL, 1);
    for (int i = 0; i < 100 && !(read8(stream, SD_CTL) & 1); i++)
        wait_ms(1);
    write8(stream, SD_CTL, 0);
    for (int i = 0; i < 100 && (read8(stream, SD_CTL) & 1); i++)
        wait_ms(1);
    write16(stream, SD_LVI, BDL_ENTRIES - 1);
    write32(stream, SD_CBL, BUFFER_BYTES);
    write16(stream, SD_FMT, FORMAT_44K_16_STEREO);
    write8(stream, SD_CTL + 2, STREAM_TAG << 4);
    written = played = 0;
}

int64_t hda_write(const uint8_t *data, size_t length)
{
    if (!present)
        return -1;
    update_position();
    uint64_t pending = written - played;
    uint64_t room = BUFFER_BYTES - BUFFER_BYTES / BDL_ENTRIES - pending;
    if (pending > BUFFER_BYTES || room > BUFFER_BYTES)
        room = 0;
    size_t count = length < room ? length : (size_t)room;
    count &= ~(size_t)3;
    for (size_t i = 0; i < count; i++)
        buffer[(written + i) % BUFFER_BYTES] = data[i];
    written += count;
    if (!running && written - played >= BUFFER_BYTES - BUFFER_BYTES / BDL_ENTRIES)
        start();
    return (int64_t)count;
}

int64_t hda_pending(void)
{
    if (!present)
        return -1;
    update_position();
    if (!running && written > played)
        start();
    return (int64_t)(written - played);
}

bool hda_present(void)
{
    return present;
}
