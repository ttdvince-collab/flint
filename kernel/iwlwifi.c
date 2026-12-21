#include "kernel.h"
#include "wpa.h"

#define CSR_HW_IF_CONFIG 0x000
#define CSR_CTXT_INFO_BOOT_CTRL 0x000
#define CSR_INT 0x008
#define CSR_INT_MASK 0x00c
#define CSR_FH_INT_STATUS 0x010
#define CSR_GP_CNTRL 0x024
#define CSR_HW_REV 0x028
#define CSR_UCODE_DRV_GP1_CLR 0x05c
#define CSR_MAC_SHADOW_REG_CTRL 0x0a8
#define CSR_GIO_CHICKEN_BITS 0x100
#define CSR_CTXT_INFO_ADDR 0x118
#define CSR_IML_DATA_ADDR 0x120
#define CSR_IML_SIZE_ADDR 0x128
#define CSR_IML_RESP_ADDR 0x12c
#define CSR_DBG_HPET_MEM_REG 0x240
#define HBUS_TARG_PRPH_WADDR 0x444
#define HBUS_TARG_PRPH_RADDR 0x448
#define HBUS_TARG_PRPH_WDAT 0x44c
#define HBUS_TARG_PRPH_RDAT 0x450
#define RFH_Q0_FRBDCB_WIDX_TRG 0x1c80
#define FH_TFDIB_CTRL0(c) (0x1900 + 8 * (c))
#define FH_TFDIB_CTRL1(c) (0x1904 + 8 * (c))
#define FH_SRVC_SRAM_ADDR(c) (0x19c8 + ((c) - 9) * 4)
#define FH_TCSR_CONFIG(c) (0x1d00 + 0x20 * (c))
#define FH_TCSR_BUF_STS(c) (0x1d08 + 0x20 * (c))
#define FH_RSCSR_STTS_WPTR 0x1bc0
#define FH_RSCSR_RBDCB_BASE 0x1bc4
#define FH_RSCSR_RBDCB_WPTR 0x1bc8
#define FH_RSCSR_RDPTR 0x1bcc
#define FH_RCSR_CONFIG 0x1c00
#define FH_RCSR_RBDCB_WPTR 0x1c08
#define FH_RCSR_FLUSH_RB_REQ 0x1c10
#define FH_UCODE_LOAD_STATUS 0x1af0
#define FH_SERVICE_CHANNEL 9
#define FH_CHUNK_MAX 0x20000
#define RELEASE_CPU_RESET 0x300c
#define WFPM_GP2 0xa030b4
#define LMPM_CHICK 0xa01ff8
#define FW_EXTENDED_START 0x40000
#define FW_EXTENDED_END 0x57fff
#define INT_FH_TX (1u << 27)
#define TLV_SEC_INIT 20
#define FH_TSSR_TX_STATUS 0x1eb0
#define FH_KW_MEM_ADDR 0x197c
#define SCD_TXFACT 0xa02c10
#define SCD_GP_CTRL 0xa02da8
#define LEGACY_QUEUES 31
#define LEGACY_TFD_RING (256 * 128)
#define FH_TSSR_TX_ERROR 0x1eb8

#define IF_CONFIG_HAP_WAKE_L1A 0x00080000
#define IF_CONFIG_NIC_READY 0x00400000
#define IF_CONFIG_PREPARE 0x08000000
#define GP_MAC_CLOCK_READY 0x00000001
#define GP_INIT_DONE 0x00000004
#define GP_MAC_ACCESS_REQ 0x00000008
#define GP_GOING_TO_SLEEP 0x00000010
#define GP_HW_RF_KILL_SW 0x08000000
#define INT_ALIVE (1u << 0)
#define INT_SW_ERR (1u << 25)
#define INT_HW_ERR (1u << 29)
#define CHICKEN_L1A_NO_L0S_RX 0x00800000
#define AUTO_FUNC_BOOT_ENA (1u << 1)
#define UREG_CPU_INIT_RUN 0xa05c44
#define UMAC_PRPH_OFFSET 0x300000

#define TLV_MAGIC 0x0a4c5749
#define TLV_SEC_RT 19
#define TLV_IML 52
#define SECTION_CPU_SEPARATOR 0xffffccccu
#define SECTION_PAGING_SEPARATOR 0xaaaabbbbu
#define MAX_SECTIONS 64
#define DRAM_ENTRIES 64

#define RX_BUFFERS 256
#define CMD_QUEUE_SIZE 32
#define TFD_SIZE 256

#define SCRATCH_RB_SIZE_4K (1u << 16)
#define SCRATCH_MTR_MODE (1u << 17)
#define SCRATCH_MTR_FORMAT_256B 0xc0000u

enum family {
    FAMILY_OLD,
    FAMILY_8000,
    FAMILY_GEN2,
    FAMILY_GEN3
};

struct chip {
    uint16_t device;
    int family;
    const char *name;
    const char *firmware;
};

static const struct chip chips[] = {
    { 0x2725, FAMILY_GEN3, "Intel Wi-Fi 6E AX210", "system/firmware/iwlwifi-ty-a0-gf-a0-89.ucode" },
    { 0x51f0, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode" },
    { 0x51f1, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode" },
    { 0x54f0, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode" },
    { 0x7a70, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode" },
    { 0x7af0, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode" },
    { 0x7e40, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode" },
    { 0x2723, FAMILY_GEN2, "Intel Wi-Fi 6 AX200", 0 },
    { 0x02f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0x06f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0x34f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0x3df0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0x43f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0x4df0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0xa0f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0 },
    { 0x2526, FAMILY_OLD, "Intel Wireless-AC 9260", 0 },
    { 0x9df0, FAMILY_OLD, "Intel Wireless-AC 9560", 0 },
    { 0xa370, FAMILY_OLD, "Intel Wireless-AC 9560", 0 },
    { 0x30dc, FAMILY_OLD, "Intel Wireless-AC 9560", 0 },
    { 0x31dc, FAMILY_OLD, "Intel Wireless-AC 9560", 0 },
    { 0x271b, FAMILY_OLD, "Intel Wireless-AC 9560", 0 },
    { 0x271c, FAMILY_OLD, "Intel Wireless-AC 9560", 0 },
    { 0x24fd, FAMILY_8000, "Intel Wireless-AC 8265", "system/firmware/iwlwifi-8265-36.ucode" },
    { 0x24f3, FAMILY_8000, "Intel Wireless-AC 8260", "system/firmware/iwlwifi-8000C-36.ucode" },
    { 0x095a, FAMILY_OLD, "Intel Wireless-AC 7265", 0 },
    { 0x095b, FAMILY_OLD, "Intel Wireless-AC 7265", 0 },
    { 0x272b, FAMILY_OLD, "Intel Wi-Fi 7 BE200", 0 },
};

struct section {
    uint32_t offset;
    const uint8_t *data;
    uint32_t length;
};

struct __attribute__((packed)) prph_scratch {
    uint16_t mac_id;
    uint16_t version;
    uint16_t size;
    uint16_t reserved0;
    uint32_t control_flags;
    uint32_t reserved1;
    uint64_t pnvm_base;
    uint32_t pnvm_size;
    uint32_t reserved2;
    uint64_t hwm_base;
    uint32_t hwm_size;
    uint32_t debug_token;
    uint64_t free_rbd_addr;
    uint32_t reserved3;
    uint64_t reduce_power_base;
    uint32_t reduce_power_size;
    uint32_t reserved4;
    uint32_t mbx_addr_0;
    uint32_t mbx_addr_1;
    uint32_t fseq_override;
    uint32_t step_analog_params;
    uint32_t reserved5[8];
    uint64_t umac_img[DRAM_ENTRIES];
    uint64_t lmac_img[DRAM_ENTRIES];
    uint64_t virtual_img[DRAM_ENTRIES];
};

struct __attribute__((packed)) context_info {
    uint16_t version;
    uint16_t size;
    uint32_t config;
    uint64_t prph_info_base;
    uint64_t cr_head_idx_base;
    uint64_t tr_tail_idx_base;
    uint64_t cr_tail_idx_base;
    uint64_t tr_head_idx_base;
    uint16_t cr_idx_size;
    uint16_t tr_idx_size;
    uint64_t mtr_base;
    uint64_t mcr_base;
    uint16_t mtr_size;
    uint16_t mcr_size;
    uint16_t mtr_doorbell_vec;
    uint16_t mcr_doorbell_vec;
    uint16_t mtr_msi_vec;
    uint16_t mcr_msi_vec;
    uint8_t mtr_opt_header;
    uint8_t mtr_opt_footer;
    uint8_t mcr_opt_header;
    uint8_t mcr_opt_footer;
    uint16_t msg_rings_ctrl_flags;
    uint16_t prph_info_msi_vec;
    uint64_t prph_scratch_base;
    uint32_t prph_scratch_size;
    uint32_t reserved;
};

struct __attribute__((packed)) rx_free_desc {
    uint16_t rbid;
    uint16_t reserved[3];
    uint64_t address;
};

struct __attribute__((packed)) rx_used_desc {
    uint32_t reserved1;
    uint16_t rbid;
    uint8_t flags;
    uint8_t reserved2[25];
};

struct dma {
    uint64_t phys;
    void *virt;
};

static const struct chip *chip;
static struct pci_device *found_device;
static volatile uint8_t *regs;
static struct section sections[MAX_SECTIONS];
static int section_count;
static const uint8_t *iml;
static uint32_t iml_length;
static uint32_t hw_rev;
static struct dma rx_free_ring;
static struct dma rx_used_ring;
static struct dma rx_status;
static struct dma rx_buffers[RX_BUFFERS];
static struct dma cmd_queue;
static struct dma scratch;
static struct dma prph_info;
static struct dma context;
static struct dma iml_copy;
static int rx_read;

static uint32_t read32(uint32_t offset)
{
    return *(volatile uint32_t *)(regs + offset);
}

static void write32(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(regs + offset) = value;
}

static void write64(uint32_t offset, uint64_t value)
{
    write32(offset, (uint32_t)value);
    write32(offset + 4, (uint32_t)(value >> 32));
}

static void set_bits(uint32_t offset, uint32_t bits)
{
    write32(offset, read32(offset) | bits);
}

static void clear_bits(uint32_t offset, uint32_t bits)
{
    write32(offset, read32(offset) & ~bits);
}

static void delay_us(int us)
{
    while (us-- > 0)
        inb(0x80);
}

static bool poll(uint32_t offset, uint32_t mask, uint32_t want, int timeout_us)
{
    for (int waited = 0; waited < timeout_us; waited += 10) {
        if ((read32(offset) & mask) == want)
            return true;
        delay_us(10);
    }
    return false;
}

static bool grab_access(void)
{
    set_bits(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
    delay_us(2);
    return poll(CSR_GP_CNTRL, GP_MAC_CLOCK_READY | GP_GOING_TO_SLEEP, GP_MAC_CLOCK_READY, 15000);
}

static void release_access(void)
{
    clear_bits(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
}

static bool write_prph(uint32_t address, uint32_t value)
{
    if (!grab_access()) {
        release_access();
        return false;
    }
    write32(HBUS_TARG_PRPH_WADDR, (address & 0x00ffffff) | (3u << 24));
    write32(HBUS_TARG_PRPH_WDAT, value);
    release_access();
    return true;
}

static bool read_prph(uint32_t address, uint32_t *value)
{
    if (!grab_access()) {
        release_access();
        return false;
    }
    write32(HBUS_TARG_PRPH_RADDR, (address & 0x000fffff) | (3u << 24));
    *value = read32(HBUS_TARG_PRPH_RDAT);
    release_access();
    return true;
}

static bool write_prph_old(uint32_t address, uint32_t value)
{
    if (!grab_access()) {
        release_access();
        return false;
    }
    write32(HBUS_TARG_PRPH_WADDR, (address & 0x000fffff) | (3u << 24));
    write32(HBUS_TARG_PRPH_WDAT, value);
    release_access();
    return true;
}

static bool write_direct(uint32_t offset, uint32_t value)
{
    if (!grab_access()) {
        release_access();
        return false;
    }
    write32(offset, value);
    release_access();
    return true;
}

static bool dma_alloc(struct dma *out, size_t bytes)
{
    size_t pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    out->phys = pmm_alloc_contiguous(pages ? pages : 1);
    if (!out->phys)
        return false;
    out->virt = phys_to_virt(out->phys);
    memset(out->virt, 0, pages * PAGE_SIZE);
    return true;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool parse_firmware(const uint8_t *data, size_t size, char *version, size_t version_size, uint32_t wanted,
                           bool need_iml)
{
    if (size < 88 || le32(data) != 0 || le32(data + 4) != TLV_MAGIC)
        return false;
    size_t name_length = 0;
    while (name_length < 63 && data[8 + name_length])
        name_length++;
    if (name_length >= version_size)
        name_length = version_size - 1;
    memcpy(version, data + 8, name_length);
    version[name_length] = 0;
    size_t offset = 88;
    while (offset + 8 <= size) {
        uint32_t type = le32(data + offset);
        uint32_t length = le32(data + offset + 4);
        const uint8_t *value = data + offset + 8;
        if (offset + 8 + length > size)
            return false;
        if (type == wanted && length >= 4 && section_count < MAX_SECTIONS) {
            sections[section_count].offset = le32(value);
            sections[section_count].data = value + 4;
            sections[section_count].length = length - 4;
            section_count++;
        } else if (type == TLV_IML) {
            iml = value;
            iml_length = length;
        }
        offset += 8 + ((length + 3) & ~3u);
    }
    return section_count > 0 && (iml || !need_iml);
}

static int count_sections(int start)
{
    int count = 0;
    while (start < section_count && sections[start].offset != SECTION_CPU_SEPARATOR &&
           sections[start].offset != SECTION_PAGING_SEPARATOR) {
        start++;
        count++;
    }
    return count;
}

static bool place_section(const struct section *section, uint64_t *slot)
{
    struct dma block;
    if (!dma_alloc(&block, section->length))
        return false;
    memcpy(block.virt, section->data, section->length);
    *slot = block.phys;
    return true;
}

static bool prepare_card(void)
{
    set_bits(CSR_HW_IF_CONFIG, IF_CONFIG_NIC_READY);
    if (poll(CSR_HW_IF_CONFIG, IF_CONFIG_NIC_READY, IF_CONFIG_NIC_READY, 50))
        return true;
    for (int attempt = 0; attempt < 10; attempt++) {
        set_bits(CSR_HW_IF_CONFIG, IF_CONFIG_PREPARE);
        for (int waited = 0; waited < 150000; waited += 200) {
            set_bits(CSR_HW_IF_CONFIG, IF_CONFIG_NIC_READY);
            if (read32(CSR_HW_IF_CONFIG) & IF_CONFIG_NIC_READY)
                return true;
            delay_us(200);
        }
        delay_us(1000);
    }
    return false;
}

static bool power_up(void)
{
    set_bits(CSR_GIO_CHICKEN_BITS, CHICKEN_L1A_NO_L0S_RX);
    set_bits(CSR_DBG_HPET_MEM_REG, 0xffff0000);
    set_bits(CSR_HW_IF_CONFIG, IF_CONFIG_HAP_WAKE_L1A);
    set_bits(CSR_GP_CNTRL, GP_INIT_DONE);
    if (!poll(CSR_GP_CNTRL, GP_MAC_CLOCK_READY, GP_MAC_CLOCK_READY, 25000))
        return false;
    delay_us(20);
    return true;
}

static bool build_rings(void)
{
    if (!dma_alloc(&rx_free_ring, RX_BUFFERS * sizeof(struct rx_free_desc)) ||
        !dma_alloc(&rx_used_ring, RX_BUFFERS * sizeof(struct rx_used_desc)) || !dma_alloc(&rx_status, PAGE_SIZE) ||
        !dma_alloc(&cmd_queue, CMD_QUEUE_SIZE * TFD_SIZE))
        return false;
    struct rx_free_desc *free_ring = rx_free_ring.virt;
    for (int i = 0; i < RX_BUFFERS; i++) {
        if (!dma_alloc(&rx_buffers[i], PAGE_SIZE))
            return false;
        free_ring[i].rbid = (uint16_t)(i + 1);
        free_ring[i].address = rx_buffers[i].phys;
    }
    return true;
}

static int log2_of(int value)
{
    int result = 0;
    while ((1 << (result + 1)) <= value)
        result++;
    return result;
}

static bool build_context(void)
{
    if (!dma_alloc(&scratch, sizeof(struct prph_scratch)) || !dma_alloc(&prph_info, PAGE_SIZE) ||
        !dma_alloc(&context, sizeof(struct context_info)) || !dma_alloc(&iml_copy, iml_length))
        return false;
    struct prph_scratch *s = scratch.virt;
    s->mac_id = (uint16_t)hw_rev;
    s->version = 0;
    s->size = (uint16_t)(sizeof(struct prph_scratch) / 4);
    s->control_flags = SCRATCH_RB_SIZE_4K | SCRATCH_MTR_MODE | SCRATCH_MTR_FORMAT_256B;
    s->free_rbd_addr = rx_free_ring.phys;
    int lmac = count_sections(0);
    int umac = count_sections(lmac + 1);
    int paging = count_sections(lmac + umac + 2);
    if (lmac > DRAM_ENTRIES || umac > DRAM_ENTRIES || paging > DRAM_ENTRIES)
        return false;
    for (int i = 0; i < lmac; i++)
        if (!place_section(&sections[i], &s->lmac_img[i]))
            return false;
    for (int i = 0; i < umac; i++)
        if (!place_section(&sections[lmac + 1 + i], &s->umac_img[i]))
            return false;
    for (int i = 0; i < paging; i++)
        if (!place_section(&sections[lmac + umac + 2 + i], &s->virtual_img[i]))
            return false;
    kprintf("wifi: firmware has %d lmac, %d umac and %d paging sections\n", lmac, umac, paging);
    struct context_info *c = context.virt;
    c->prph_info_base = prph_info.phys;
    c->prph_scratch_base = scratch.phys;
    c->prph_scratch_size = sizeof(struct prph_scratch);
    c->cr_head_idx_base = rx_status.phys;
    c->tr_tail_idx_base = prph_info.phys + PAGE_SIZE / 2;
    c->cr_tail_idx_base = prph_info.phys + 3 * PAGE_SIZE / 4;
    c->mtr_base = cmd_queue.phys;
    c->mcr_base = rx_used_ring.phys;
    c->mtr_size = (uint16_t)(log2_of(CMD_QUEUE_SIZE) - 3);
    c->mcr_size = (uint16_t)log2_of(RX_BUFFERS);
    memcpy(iml_copy.virt, iml, iml_length);
    return true;
}

static bool wait_for_alive_packet(char *version, size_t size)
{
    volatile uint16_t *closed = rx_status.virt;
    for (int waited = 0; waited < 2000000; waited += 100) {
        int count = *closed & 0xfff;
        while (rx_read != count) {
            struct rx_used_desc *used = (struct rx_used_desc *)rx_used_ring.virt + (rx_read & (RX_BUFFERS - 1));
            int rbid = used->rbid;
            rx_read = (rx_read + 1) & 0xfff;
            if (rbid < 1 || rbid > RX_BUFFERS)
                continue;
            const uint8_t *packet = rx_buffers[rbid - 1].virt;
            uint8_t command = packet[4];
            uint8_t group = packet[5];
            kprintf("wifi: firmware sent packet %x in group %x\n", command, group);
            if (command == 1 && group == 0) {
                uint16_t status = (uint16_t)(packet[8] | packet[9] << 8);
                uint32_t major = le32(packet + 12);
                uint32_t minor = le32(packet + 16);
                format(version, size, "%u.%x", major, minor);
                return status == 0xcafe;
            }
        }
        delay_us(100);
    }
    return false;
}

static void boot_gen3(const struct pci_device *dev)
{
    struct file_node *file = fs_find(chip->firmware);
    if (!file) {
        wifi_set_state(WIFI_FAILED, "%s found, but its firmware file is missing", chip->name);
        return;
    }
    char version[64];
    if (!parse_firmware(file->data, file->size, version, sizeof(version), TLV_SEC_RT, true)) {
        wifi_set_state(WIFI_FAILED, "%s found, but its firmware file could not be read", chip->name);
        return;
    }
    kprintf("wifi: firmware %s, %d sections, iml %u bytes\n", version, section_count, iml_length);
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x6);
    regs = pci_map_bar(dev, 0, 0x2000);
    if (!regs) {
        wifi_set_state(WIFI_FAILED, "%s found, but its registers could not be mapped", chip->name);
        return;
    }
    hw_rev = read32(CSR_HW_REV);
    kprintf("wifi: hardware revision %x\n", hw_rev);
    if (!prepare_card()) {
        wifi_set_state(WIFI_FAILED, "%s did not become ready (step 1 of 5)", chip->name);
        return;
    }
    set_bits(0x020, 0x80);
    delay_us(6000);
    if (!prepare_card()) {
        wifi_set_state(WIFI_FAILED, "%s did not come back after a reset (step 1 of 5)", chip->name);
        return;
    }
    write32(CSR_INT_MASK, 0);
    write32(CSR_INT, 0xffffffff);
    write32(CSR_FH_INT_STATUS, 0xffffffff);
    write32(CSR_UCODE_DRV_GP1_CLR, 0x2);
    write32(CSR_UCODE_DRV_GP1_CLR, 0x4);
    if (!(read32(CSR_GP_CNTRL) & GP_HW_RF_KILL_SW)) {
        wifi_set_state(WIFI_FAILED, "%s is switched off by the airplane mode switch", chip->name);
        return;
    }
    if (!power_up()) {
        wifi_set_state(WIFI_FAILED, "%s did not power up (step 2 of 5)", chip->name);
        return;
    }
    if (!build_rings() || !build_context()) {
        wifi_set_state(WIFI_FAILED, "%s: not enough memory for the firmware (step 3 of 5)", chip->name);
        return;
    }
    set_bits(CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);
    write64(CSR_CTXT_INFO_ADDR, context.phys);
    write64(CSR_IML_DATA_ADDR, iml_copy.phys);
    write32(CSR_IML_SIZE_ADDR, iml_length);
    set_bits(CSR_CTXT_INFO_BOOT_CTRL, AUTO_FUNC_BOOT_ENA);
    if (!write_prph(UREG_CPU_INIT_RUN + UMAC_PRPH_OFFSET, 1)) {
        wifi_set_state(WIFI_FAILED, "%s did not accept the firmware start (step 4 of 5)", chip->name);
        return;
    }
    uint32_t cause = 0;
    for (int waited = 0; waited < 2000000 && !(cause & (INT_ALIVE | INT_SW_ERR | INT_HW_ERR)); waited += 100) {
        cause = read32(CSR_INT);
        delay_us(100);
    }
    write32(CSR_INT, cause);
    if (!(cause & INT_ALIVE)) {
        wifi_set_state(WIFI_FAILED, "%s firmware did not start (step 4 of 5, cause %x, iml %x)", chip->name, cause,
                       read32(CSR_IML_RESP_ADDR));
        return;
    }
    write32(RFH_Q0_FRBDCB_WIDX_TRG, (RX_BUFFERS - 1) & ~7u);
    char running[32];
    if (!wait_for_alive_packet(running, sizeof(running))) {
        wifi_set_state(WIFI_FAILED, "%s firmware started but did not report in (step 5 of 5)", chip->name);
        return;
    }
    wifi_set_state(WIFI_STARTING, "%s firmware %s is running. Scanning for networks comes in the next update.",
                   chip->name, running);
}

static struct dma chunk_buffer;
static struct dma legacy_rbd;
static char load_error[128];
static int failed_section = -1;

static bool load_chunk(uint32_t destination, uint32_t length)
{
    write32(CSR_INT, INT_FH_TX);
    write32(CSR_FH_INT_STATUS, 0x3);
    if (!grab_access()) {
        release_access();
        format(load_error, sizeof(load_error), "the chip did not wake up, gp %x", read32(CSR_GP_CNTRL));
        return false;
    }
    write32(FH_TCSR_CONFIG(FH_SERVICE_CHANNEL), 0);
    write32(FH_SRVC_SRAM_ADDR(FH_SERVICE_CHANNEL), destination);
    write32(FH_TFDIB_CTRL0(FH_SERVICE_CHANNEL), (uint32_t)chunk_buffer.phys);
    write32(FH_TFDIB_CTRL1(FH_SERVICE_CHANNEL), (uint32_t)((chunk_buffer.phys >> 32) & 0xf) << 28 | length);
    write32(FH_TCSR_BUF_STS(FH_SERVICE_CHANNEL), (1u << 20) | (1u << 12) | 0x3);
    write32(FH_TCSR_CONFIG(FH_SERVICE_CHANNEL), 0x80000000u | 0x00100000u);
    release_access();
    uint32_t idle_bit = (1u << FH_SERVICE_CHANNEL) << 16;
    for (int waited = 0; waited < 1000000; waited += 50) {
        uint32_t cause = read32(CSR_INT);
        uint32_t fh = read32(CSR_FH_INT_STATUS);
        bool idle = false;
        if (waited >= 2000 && grab_access())
            idle = (read32(FH_TSSR_TX_STATUS) & idle_bit) != 0;
        if (waited >= 2000)
            release_access();
        if ((cause & INT_FH_TX) || (fh & 0x3) || idle) {
            write32(CSR_INT, INT_FH_TX);
            write32(CSR_FH_INT_STATUS, 0x3);
            return true;
        }
        delay_us(50);
    }
    uint32_t status = 0, error = 0;
    if (grab_access()) {
        status = read32(FH_TSSR_TX_STATUS);
        error = read32(FH_TSSR_TX_ERROR);
    }
    release_access();
    uint32_t rx_status = 0;
    if (grab_access())
        rx_status = read32(0x1c44);
    release_access();
    format(load_error, sizeof(load_error), "tx error %x, tx status %x, rx status %x, int %x, fh %x", error, status,
           rx_status, read32(CSR_INT), read32(CSR_FH_INT_STATUS));
    return false;
}

static bool load_section(const struct section *section)
{
    for (uint32_t offset = 0; offset < section->length; offset += FH_CHUNK_MAX) {
        uint32_t length = section->length - offset < FH_CHUNK_MAX ? section->length - offset : FH_CHUNK_MAX;
        uint32_t destination = section->offset + offset;
        bool extended = destination >= FW_EXTENDED_START && destination <= FW_EXTENDED_END;
        uint32_t chick = 0;
        if (extended && read_prph(LMPM_CHICK, &chick))
            write_prph_old(LMPM_CHICK, chick | 1);
        memcpy(chunk_buffer.virt, section->data + offset, length);
        bool ok = load_chunk(destination, length);
        if (extended && read_prph(LMPM_CHICK, &chick))
            write_prph_old(LMPM_CHICK, chick & ~1u);
        if (!ok)
            return false;
    }
    return true;
}

static bool load_cpu(int cpu, int *index)
{
    int shift = cpu == 1 ? 0 : 16;
    uint32_t number = 1;
    int i = cpu == 1 ? 0 : *index + 1;
    for (; i < section_count; i++) {
        if (sections[i].offset == SECTION_CPU_SEPARATOR || sections[i].offset == SECTION_PAGING_SEPARATOR)
            break;
        failed_section = i;
        if (!load_section(&sections[i]))
            return false;
        if (!grab_access()) {
            release_access();
            return false;
        }
        uint32_t status = read32(FH_UCODE_LOAD_STATUS);
        write32(FH_UCODE_LOAD_STATUS, status | number << shift);
        release_access();
        number = number << 1 | 1;
    }
    *index = i;
    return write_direct(FH_UCODE_LOAD_STATUS, cpu == 1 ? 0xffff : 0xffffffff);
}

#define CMD_SLOT_BYTES 4096
#define CMD_SLOTS 32
#define PHY_DB_MAX 40
#define SCAN_CHANNELS 52

static struct dma keep_warm;
static struct dma legacy_tfd;
static struct dma cmd_ring;
static struct dma aux_ring;
static struct dma cmd_buffers;
static struct dma bc_tables;
static struct dma paging_css;
static struct dma paging_blocks;
static int cmd_write;
static int rx_done;
static int rx_write;
static uint8_t mac_address[6];
static const uint8_t *fw_data;
static size_t fw_size;
static bool alive_seen;
static uint16_t alive_status;
static bool init_complete;
static bool scan_done;
static bool running_8000;
static uint8_t rx_phy[68];
static bool rx_phy_valid;
static int wait_index = -1;
static uint8_t *response_buffer;
static size_t response_max;
static size_t response_length;
static bool response_ready;
static char last_error[80];

struct phy_entry {
    uint16_t type;
    uint16_t group;
    uint16_t length;
    uint8_t *data;
};

static struct phy_entry phy_db[PHY_DB_MAX];
static int phy_count;

static const uint8_t scan_channels[] = { 1,  2,  3,  4,  5,  6,   7,   8,   9,   10,  11,
                                         12, 13, 36, 40, 44, 48, 149, 153, 157, 161, 165 };

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static bool alloc_once(struct dma *buffer, size_t bytes)
{
    return buffer->phys || dma_alloc(buffer, bytes);
}

static bool write_sram(uint32_t address, const uint32_t *values, int count)
{
    if (!grab_access()) {
        release_access();
        return false;
    }
    write32(0x410, address);
    for (int i = 0; i < count; i++)
        write32(0x418, values ? values[i] : 0);
    release_access();
    return true;
}

static void store_phy_entry(const uint8_t *payload, size_t length)
{
    if (length < 4)
        return;
    uint16_t type = le16(payload);
    uint16_t size = le16(payload + 2);
    if (4u + size > length || size == 0)
        return;
    uint16_t group = (type == 4 || type == 5) && size >= 2 ? le16(payload + 4) : 0;
    struct phy_entry *entry = 0;
    for (int i = 0; i < phy_count; i++)
        if (phy_db[i].type == type && phy_db[i].group == group)
            entry = &phy_db[i];
    if (!entry) {
        if (phy_count == PHY_DB_MAX)
            return;
        entry = &phy_db[phy_count++];
    } else {
        kfree(entry->data);
    }
    entry->type = type;
    entry->group = group;
    entry->length = size;
    entry->data = kmalloc(size);
    if (entry->data)
        memcpy(entry->data, payload + 4, size);
}

static void scan_result(const uint8_t *payload, size_t length)
{
    if (length < 8 || !rx_phy_valid)
        return;
    size_t bytes = le16(payload);
    if (4 + bytes + 4 > length || bytes < 36)
        return;
    const uint8_t *frame = payload + 4;
    uint32_t status = le32(frame + bytes);
    if ((status & 3) != 3)
        return;
    if (frame[0] != 0x80 && frame[0] != 0x50)
        return;
    struct wpa_network network;
    if (!wpa_parse_beacon(frame + 24, bytes - 24, &network) || !network.ssid[0])
        return;
    uint32_t energy = le32(rx_phy + 0x1c);
    int a = (int)(energy & 0xff);
    int b = (int)((energy >> 8) & 0xff);
    int signal = -128;
    if (a && -a > signal)
        signal = -a;
    if (b && -b > signal)
        signal = -b;
    int channel = network.channel ? network.channel : le16(rx_phy + 0x16);
    wifi_add_network(network.ssid, signal, network.secure, channel);
}

static void handle_packet(const uint8_t *packet, size_t payload_length)
{
    uint8_t command = packet[4];
    uint16_t sequence = le16(packet + 6);
    const uint8_t *payload = packet + 8;
    if (!(sequence & 0x8000) && ((sequence >> 8) & 0x1f) == 0 && wait_index == (sequence & 0xff)) {
        size_t take = payload_length < response_max ? payload_length : response_max;
        if (response_buffer && take)
            memcpy(response_buffer, payload, take);
        response_length = payload_length;
        response_ready = true;
    }
    switch (command) {
    case 0x01:
        alive_seen = true;
        alive_status = payload_length >= 2 ? le16(payload) : 0;
        break;
    case 0x02:
        if (payload_length >= 8)
            format(last_error, sizeof(last_error), "firmware rejected command %x (error %x)", payload[4],
                   le32(payload));
        break;
    case 0x04:
        init_complete = true;
        break;
    case 0x6b:
        store_phy_entry(payload, payload_length);
        break;
    case 0xc0:
        if (payload_length >= sizeof(rx_phy)) {
            memcpy(rx_phy, payload, sizeof(rx_phy));
            rx_phy_valid = true;
        }
        break;
    case 0xc1:
        scan_result(payload, payload_length);
        break;
    case 0x0f:
        if (sequence & 0x8000)
            scan_done = true;
        break;
    default:
        break;
    }
}

static void rx_poll(void)
{
    volatile uint16_t *closed = rx_status.virt;
    int count = closed[0] & 0xfff;
    bool moved = false;
    while (rx_done != count) {
        const uint8_t *rb = rx_buffers[rx_done & (RX_BUFFERS - 1)].virt;
        size_t offset = 0;
        while (offset + 8 < PAGE_SIZE) {
            uint32_t flags = le32(rb + offset);
            if (flags == 0x55550000)
                break;
            size_t size = flags & 0x3fff;
            if (size + 4 < 8 || offset + 4 + size > PAGE_SIZE)
                break;
            handle_packet(rb + offset, size - 4);
            offset += (size + 4 + 63) & ~(size_t)63;
        }
        rx_done = (rx_done + 1) & 0xfff;
        rx_write = (rx_write + 1) & (RX_BUFFERS - 1);
        moved = true;
    }
    if (moved)
        write32(FH_RSCSR_RBDCB_WPTR, (uint32_t)rx_write & ~7u);
}

static void set_tb(uint8_t *tfd, int index, uint64_t address, uint32_t length)
{
    uint8_t *tb = tfd + 4 + 6 * index;
    put32(tb, (uint32_t)address);
    put16(tb + 4, (uint16_t)(length << 4 | ((address >> 32) & 0xf)));
    tfd[3] = (uint8_t)(index + 1);
}

static int send_command(uint8_t group, uint8_t command, const void *payload, size_t length, void *response,
                        size_t max, int timeout_ms)
{
    size_t header = group ? 8 : 4;
    if (header + length > CMD_SLOT_BYTES)
        return -1;
    int index = cmd_write;
    int slot = index & (CMD_SLOTS - 1);
    uint8_t *buffer = (uint8_t *)cmd_buffers.virt + slot * CMD_SLOT_BYTES;
    uint64_t phys = cmd_buffers.phys + (uint64_t)slot * CMD_SLOT_BYTES;
    memset(buffer, 0, header);
    buffer[0] = command;
    buffer[1] = group;
    put16(buffer + 2, (uint16_t)index);
    if (group)
        put16(buffer + 4, (uint16_t)length);
    if (length)
        memcpy(buffer + header, payload, length);
    size_t total = header + length;
    uint8_t *tfd = (uint8_t *)cmd_ring.virt + index * 128;
    memset(tfd, 0, 128);
    set_tb(tfd, 0, phys, total < 20 ? (uint32_t)total : 20);
    if (total > 20)
        set_tb(tfd, 1, phys + 20, (uint32_t)(total - 20));
    response_buffer = response;
    response_max = max;
    response_length = 0;
    response_ready = false;
    wait_index = index;
    cmd_write = (index + 1) & 0xff;
    write32(0x460, (uint32_t)cmd_write);
    for (int waited = 0; waited < timeout_ms * 10; waited++) {
        rx_poll();
        if (response_ready)
            break;
        if (read32(CSR_INT) & INT_SW_ERR) {
            format(last_error, sizeof(last_error), "the firmware crashed");
            break;
        }
        delay_us(100);
    }
    wait_index = -1;
    return response_ready ? (int)response_length : -1;
}

static bool wait_for(bool *flag, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms * 10; waited++) {
        rx_poll();
        if (*flag)
            return true;
        if (read32(CSR_INT) & INT_SW_ERR)
            return false;
        delay_us(100);
    }
    return false;
}

static bool setup_rx(void)
{
    if (!alloc_once(&legacy_rbd, RX_BUFFERS * 4) || !alloc_once(&rx_status, PAGE_SIZE))
        return false;
    uint32_t *ring = legacy_rbd.virt;
    for (int i = 0; i < RX_BUFFERS; i++) {
        if (!alloc_once(&rx_buffers[i], PAGE_SIZE))
            return false;
        ring[i] = (uint32_t)(rx_buffers[i].phys >> 8);
    }
    memset(rx_status.virt, 0, PAGE_SIZE);
    rx_done = 0;
    rx_write = RX_BUFFERS - 1;
    if (!grab_access()) {
        release_access();
        return false;
    }
    write32(FH_RCSR_CONFIG, 0);
    write32(FH_RCSR_RBDCB_WPTR, 0);
    write32(FH_RCSR_FLUSH_RB_REQ, 0);
    write32(FH_RSCSR_RDPTR, 0);
    write32(FH_RSCSR_RBDCB_WPTR, 0);
    write32(FH_RSCSR_RBDCB_BASE, (uint32_t)(legacy_rbd.phys >> 8));
    write32(FH_RSCSR_STTS_WPTR, (uint32_t)(rx_status.phys >> 4));
    write32(FH_RCSR_CONFIG, 0x80000000u | 0x4u | 0x1000u | (0x11u << 4) | (8u << 20));
    release_access();
    *(volatile uint8_t *)(regs + 0x004) = 0x40;
    write32(FH_RSCSR_RBDCB_WPTR, (uint32_t)rx_write & ~7u);
    return true;
}

static uint32_t legacy_queue_register(int queue)
{
    if (queue < 16)
        return 0x19d0 + 4u * (uint32_t)queue;
    if (queue < 20)
        return 0x1bf0 + 4u * (uint32_t)(queue - 16);
    return 0x1b20 + 4u * (uint32_t)(queue - 20);
}

static bool setup_tx(void)
{
    if (!alloc_once(&keep_warm, PAGE_SIZE) || !alloc_once(&legacy_tfd, LEGACY_TFD_RING) ||
        !alloc_once(&cmd_ring, LEGACY_TFD_RING) || !alloc_once(&aux_ring, LEGACY_TFD_RING) ||
        !alloc_once(&cmd_buffers, CMD_SLOTS * CMD_SLOT_BYTES) || !alloc_once(&bc_tables, 640 * 2 * LEGACY_QUEUES))
        return false;
    memset(cmd_ring.virt, 0, LEGACY_TFD_RING);
    memset(aux_ring.virt, 0, LEGACY_TFD_RING);
    cmd_write = 0;
    if (!write_prph_old(SCD_TXFACT, 0) || !write_direct(FH_KW_MEM_ADDR, (uint32_t)(keep_warm.phys >> 4)))
        return false;
    for (int queue = 0; queue < LEGACY_QUEUES; queue++) {
        uint64_t ring = queue == 0 ? cmd_ring.phys : queue == 1 ? aux_ring.phys : legacy_tfd.phys;
        if (!write_direct(legacy_queue_register(queue), (uint32_t)(ring >> 8)))
            return false;
    }
    uint32_t control = 0;
    if (read_prph(SCD_GP_CTRL, &control))
        write_prph_old(SCD_GP_CTRL, control | (1u << 18) | 1u);
    return true;
}

static bool start_scheduler(void)
{
    uint32_t base = 0;
    if (!read_prph(0xa02c00, &base))
        return false;
    write_sram(base + 0x600, 0, 135);
    write_prph_old(0xa02c08, (uint32_t)(bc_tables.phys >> 10));
    write_prph_old(0xa02e54, 0);
    write_prph_old(0xa02d0c, 0x00080000);
    uint32_t aggregate = 0;
    if (read_prph(0xa02e48, &aggregate))
        write_prph_old(0xa02e48, aggregate & ~1u);
    cmd_write = 0;
    write32(0x460, 0);
    write_prph_old(0xa02c68, 0);
    uint32_t context[2] = { 0, 0x00400040 };
    write_sram(base + 0x600, context, 2);
    write_prph_old(0xa02d0c, 0x017f001f);
    write_prph_old(0xa02e54, 1);
    write_prph_old(SCD_TXFACT, 0xff);
    for (int channel = 0; channel < 8; channel++)
        write_direct(0x1d00 + 0x20u * (uint32_t)channel, 0x80000008);
    if (grab_access()) {
        uint32_t chicken = read32(0x1e98);
        write32(0x1e98, chicken | 2);
    }
    release_access();
    kprintf("wifi: scheduler started at %x\n", base);
    return true;
}

static void stop_device(void)
{
    write32(CSR_INT_MASK, 0);
    write32(CSR_INT, 0xffffffff);
    write_prph_old(SCD_TXFACT, 0);
    if (grab_access()) {
        for (int channel = 0; channel < 8; channel++)
            write32(0x1d00 + 0x20u * (uint32_t)channel, 0);
        for (int waited = 0; waited < 5000 && (read32(FH_TSSR_TX_STATUS) & 0x00ff0000) != 0x00ff0000; waited += 10)
            delay_us(10);
        write32(FH_RCSR_CONFIG, 0);
        for (int waited = 0; waited < 1000 && !(read32(0x1c44) & 0x01000000); waited += 10)
            delay_us(10);
    }
    release_access();
    set_bits(0x020, 0x200);
    poll(0x020, 0x100, 0x100, 100);
    set_bits(0x020, 0x80);
    delay_us(6000);
    clear_bits(CSR_GP_CNTRL, GP_INIT_DONE);
}

static bool load_image(uint32_t tlv, const struct pci_device *dev, char *step, size_t step_size)
{
    char version[64];
    section_count = 0;
    if (!parse_firmware(fw_data, fw_size, version, sizeof(version), tlv, false)) {
        format(step, step_size, "could not read the firmware file");
        return false;
    }
    if (!prepare_card()) {
        format(step, step_size, "the chip did not become ready");
        return false;
    }
    set_bits(0x020, 0x80);
    delay_us(6000);
    if (!prepare_card()) {
        format(step, step_size, "the chip did not come back after a reset");
        return false;
    }
    write32(CSR_INT_MASK, 0);
    write32(CSR_INT, 0xffffffff);
    write32(CSR_FH_INT_STATUS, 0xffffffff);
    if (!(read32(CSR_GP_CNTRL) & GP_HW_RF_KILL_SW)) {
        format(step, step_size, "it is switched off by the airplane mode switch");
        return false;
    }
    write32(CSR_UCODE_DRV_GP1_CLR, 0x2);
    write32(CSR_UCODE_DRV_GP1_CLR, 0x4);
    if (!power_up()) {
        format(step, step_size, "the chip did not power up");
        return false;
    }
    set_bits(CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);
    if (!alloc_once(&chunk_buffer, FH_CHUNK_MAX) || !setup_rx() || !setup_tx()) {
        format(step, step_size, "not enough memory");
        return false;
    }
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x400);
    write32(CSR_INT, 0xffffffff);
    write32(CSR_FH_INT_STATUS, 0xffffffff);
    write32(CSR_INT_MASK, INT_FH_TX);
    write_prph_old(WFPM_GP2, 0x01010101);
    write_prph_old(RELEASE_CPU_RESET, 1u << 24);
    int index = 0;
    if (!load_cpu(1, &index) || !load_cpu(2, &index)) {
        format(step, step_size, "firmware copy failed at section %d: %s", failed_section + 1, load_error);
        return false;
    }
    alive_seen = false;
    write32(CSR_INT_MASK, INT_ALIVE | INT_SW_ERR | INT_HW_ERR);
    uint32_t cause = 0;
    for (int waited = 0; waited < 2000000 && !(cause & (INT_ALIVE | INT_SW_ERR)); waited += 100) {
        cause = read32(CSR_INT);
        delay_us(100);
    }
    write32(CSR_INT, cause);
    write32(CSR_INT_MASK, 0);
    if (!(cause & INT_ALIVE)) {
        format(step, step_size, "the firmware did not start (cause %x)", cause);
        return false;
    }
    if (!wait_for(&alive_seen, 2000) || alive_status != 0xcafe) {
        format(step, step_size, "the firmware did not report in (status %x)", alive_status);
        return false;
    }
    if (!start_scheduler()) {
        format(step, step_size, "the transmit scheduler did not start");
        return false;
    }
    kprintf("wifi: firmware %s running\n", tlv == TLV_SEC_INIT ? "calibration image" : "main image");
    return true;
}

static bool read_mac(void)
{
    uint8_t request[8] = { 0, 0, 11, 0, 0, 0, 0, 8 };
    uint8_t reply[2056];
    int length = send_command(0, 0x88, request, sizeof(request), reply, sizeof(reply), 500);
    if (length >= 16 && le16(reply + 6) == 0 && le16(reply + 2) >= 8) {
        const uint8_t *mac = reply + 8 + 2;
        bool zero = !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
        bool placeholder = mac[0] == 0x02 && mac[1] == 0xcc && mac[2] == 0xaa;
        if (!zero && !(mac[0] & 1) && !placeholder) {
            memcpy(mac_address, mac, 6);
            return true;
        }
    }
    uint32_t a0 = 0, a1 = 0;
    if (!read_prph(0xa03080, &a0) || !read_prph(0xa03084, &a1))
        return false;
    uint8_t mac[6] = { (uint8_t)(a0 >> 24), (uint8_t)(a0 >> 16), (uint8_t)(a0 >> 8),
                       (uint8_t)a0,         (uint8_t)(a1 >> 8),  (uint8_t)a1 };
    memcpy(mac_address, mac, 6);
    return !(mac[0] & 1) && (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
}

static bool command_ok(const char *name, char *step, size_t step_size, int length)
{
    if (length >= 0)
        return true;
    format(step, step_size, "%s got no answer%s%s", name, last_error[0] ? ": " : "", last_error);
    return false;
}

static bool send_phy_config(bool init)
{
    uint8_t phy[12];
    put32(phy, 0x00330018);
    put32(phy + 4, init ? 0x1b8e00dbu : 0x088e10dbu);
    put32(phy + 8, init ? 0 : 0x0b02909bu);
    return send_command(0, 0x6a, phy, sizeof(phy), 0, 0, 500) >= 0;
}

static bool run_calibration(char *step, size_t step_size)
{
    uint8_t antennas[4] = { 3, 0, 0, 0 };
    if (!read_mac()) {
        format(step, step_size, "could not read the Wi-Fi address");
        return false;
    }
    kprintf("wifi: address %x:%x:%x:%x:%x:%x\n", mac_address[0], mac_address[1], mac_address[2], mac_address[3],
            mac_address[4], mac_address[5]);
    if (!command_ok("antenna setup", step, step_size, send_command(0, 0x98, antennas, 4, 0, 0, 500)))
        return false;
    init_complete = false;
    phy_count = 0;
    if (!send_phy_config(true)) {
        format(step, step_size, "calibration setup got no answer %s", last_error);
        return false;
    }
    if (!wait_for(&init_complete, 3000)) {
        format(step, step_size, "calibration did not finish (%d results)", phy_count);
        return false;
    }
    kprintf("wifi: calibration done, %d results\n", phy_count);
    return true;
}

static int section_index(uint32_t offset_mark)
{
    for (int i = 0; i < section_count; i++)
        if (sections[i].offset == offset_mark)
            return i;
    return -1;
}

static bool send_paging(char *step, size_t step_size)
{
    int separator = section_index(SECTION_PAGING_SEPARATOR);
    if (separator < 0 || separator + 2 >= section_count) {
        format(step, step_size, "the firmware has no paging sections");
        return false;
    }
    const struct section *css = &sections[separator + 1];
    const struct section *data = &sections[separator + 2];
    uint32_t pages = (data->length + PAGE_SIZE - 1) / PAGE_SIZE;
    uint32_t blocks = (pages + 7) / 8;
    if (!alloc_once(&paging_css, PAGE_SIZE) || !alloc_once(&paging_blocks, (size_t)blocks * 8 * PAGE_SIZE) ||
        css->length > PAGE_SIZE || blocks > 32) {
        format(step, step_size, "not enough memory for firmware paging");
        return false;
    }
    memset(paging_css.virt, 0, PAGE_SIZE);
    memcpy(paging_css.virt, css->data, css->length);
    memset(paging_blocks.virt, 0, (size_t)blocks * 8 * PAGE_SIZE);
    memcpy(paging_blocks.virt, data->data, data->length);
    uint8_t command[144];
    memset(command, 0, sizeof(command));
    uint32_t last = pages - (blocks - 1) * 8;
    put32(command, (1u << 9) | (1u << 8) | last);
    put32(command + 4, 15);
    put32(command + 8, blocks);
    put32(command + 12, (uint32_t)(paging_css.phys >> 12));
    for (uint32_t i = 0; i < blocks; i++)
        put32(command + 16 + 4 * i, (uint32_t)((paging_blocks.phys + (uint64_t)i * 8 * PAGE_SIZE) >> 12));
    return command_ok("firmware paging", step, step_size, send_command(1, 0x4f, command, sizeof(command), 0, 0, 500));
}

static bool send_phy_db(char *step, size_t step_size)
{
    static const uint16_t order[] = { 1, 2, 4, 5 };
    for (int o = 0; o < 4; o++) {
        for (int group = 0; group < 64; group++) {
            for (int i = 0; i < phy_count; i++) {
                struct phy_entry *entry = &phy_db[i];
                if (entry->type != order[o] || !entry->data || (order[o] >= 4 && entry->group != group) ||
                    (order[o] < 4 && group != 0))
                    continue;
                uint8_t *payload = kmalloc(4u + entry->length);
                if (!payload)
                    return false;
                put16(payload, entry->type);
                put16(payload + 2, entry->length);
                memcpy(payload + 4, entry->data, entry->length);
                int length = send_command(0, 0x6c, payload, 4u + entry->length, 0, 0, 500);
                kfree(payload);
                if (!command_ok("calibration data", step, step_size, length))
                    return false;
            }
        }
    }
    return true;
}

static bool configure_runtime(char *step, size_t step_size)
{
    uint8_t antennas[4] = { 3, 0, 0, 0 };
    if (!send_paging(step, step_size) ||
        !command_ok("antenna setup", step, step_size, send_command(0, 0x98, antennas, 4, 0, 0, 500)) ||
        !send_phy_db(step, step_size))
        return false;
    if (!send_phy_config(false)) {
        format(step, step_size, "radio setup got no answer %s", last_error);
        return false;
    }
    uint8_t coex[8];
    put32(coex, 1);
    put32(coex + 4, 0x15);
    send_command(0, 0x9b, coex, sizeof(coex), 0, 0, 500);
    uint8_t dqa[4] = { 0, 0, 0, 0 };
    if (!command_ok("queue mode", step, step_size, send_command(5, 0x00, dqa, sizeof(dqa), 0, 0, 500)))
        return false;
    write32(0x460, 0x100);
    uint8_t queue[12] = { 0, 1, 8, 1, 1, 0, 5, 64, 0, 0, 0, 0 };
    if (!command_ok("scan queue", step, step_size, send_command(0, 0x1d, queue, sizeof(queue), 0, 0, 500)))
        return false;
    uint8_t station[48];
    memset(station, 0, sizeof(station));
    put16(station + 2, 0xffff);
    put32(station + 4, 4);
    station[0x10] = 1;
    station[0x23] = 4;
    put32(station + 0x28, 2);
    uint8_t reply[8];
    int length = send_command(0, 0x18, station, sizeof(station), reply, sizeof(reply), 500);
    if (!command_ok("scan station", step, step_size, length))
        return false;
    uint8_t power[4] = { 0, 0, 0, 0 };
    send_command(0, 0x77, power, sizeof(power), 0, 0, 500);
    uint8_t mcc[32];
    memset(mcc, 0, sizeof(mcc));
    put16(mcc, 0x5a5a);
    mcc[2] = 0x10;
    uint8_t mcc_reply[256];
    if (!command_ok("region setup", step, step_size,
                    send_command(0, 0xc8, mcc, sizeof(mcc), mcc_reply, sizeof(mcc_reply), 1000)))
        return false;
    kprintf("wifi: region %c%c\n", mcc_reply[5] ? mcc_reply[5] : '0', mcc_reply[4] ? mcc_reply[4] : '0');
    uint8_t config[36 + SCAN_CHANNELS];
    memset(config, 0, sizeof(config));
    put32(config, 0x0002ef09u | (uint32_t)sizeof(scan_channels) << 26);
    put32(config + 4, 3);
    put32(config + 8, 3);
    put32(config + 12, 0x0fff0fff);
    config[0x18] = 10;
    config[0x19] = 110;
    config[0x1a] = 44;
    config[0x1b] = 90;
    memcpy(config + 0x1c, mac_address, 6);
    config[0x22] = 1;
    config[0x23] = 0;
    memcpy(config + 0x24, scan_channels, sizeof(scan_channels));
    if (!command_ok("scan setup", step, step_size, send_command(1, 0x0c, config, sizeof(config), 0, 0, 500)))
        return false;
    uint8_t context[148];
    memset(context, 0, sizeof(context));
    put32(context + 4, 1);
    put32(context + 8, 5);
    memcpy(context + 0x10, mac_address, 6);
    put32(context + 0x20, 0x0f);
    put32(context + 0x24, 0x15);
    put32(context + 0x34, 0x44);
    static const uint16_t edca[4][4] = { { 15, 1023, 7, 0 }, { 15, 1023, 3, 0 }, { 7, 15, 2, 3008 }, { 3, 7, 2, 1504 } };
    for (int ac = 0; ac < 4; ac++) {
        uint8_t *entry = context + 0x3c + ac * 8;
        put16(entry, edca[ac][0]);
        put16(entry + 2, edca[ac][1]);
        entry[4] = (uint8_t)edca[ac][2];
        entry[5] = (uint8_t)(1u << ac);
        put16(entry + 6, edca[ac][3]);
    }
    return command_ok("interface setup", step, step_size, send_command(0, 0x28, context, sizeof(context), 0, 0, 500));
}

static void boot_8000(const struct pci_device *dev)
{
    struct file_node *file = fs_find(chip->firmware);
    if (!file) {
        wifi_set_state(WIFI_FAILED, "%s found, but its firmware file is missing", chip->name);
        return;
    }
    fw_data = file->data;
    fw_size = file->size;
    running_8000 = false;
    last_error[0] = 0;
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x6);
    regs = pci_map_bar(dev, 0, 0x2000);
    if (!regs) {
        wifi_set_state(WIFI_FAILED, "%s found, but its registers could not be mapped", chip->name);
        return;
    }
    hw_rev = read32(CSR_HW_REV);
    char step[112];
    wifi_set_state(WIFI_STARTING, "Starting %s: calibration firmware", chip->name);
    if (!load_image(TLV_SEC_INIT, dev, step, sizeof(step))) {
        wifi_set_state(WIFI_FAILED, "%s calibration firmware: %s", chip->name, step);
        return;
    }
    if (!run_calibration(step, sizeof(step))) {
        wifi_set_state(WIFI_FAILED, "%s calibration: %s", chip->name, step);
        return;
    }
    stop_device();
    wifi_set_state(WIFI_STARTING, "Starting %s: main firmware", chip->name);
    if (!load_image(TLV_SEC_RT, dev, step, sizeof(step))) {
        wifi_set_state(WIFI_FAILED, "%s main firmware: %s", chip->name, step);
        return;
    }
    if (!configure_runtime(step, sizeof(step))) {
        wifi_set_state(WIFI_FAILED, "%s setup: %s", chip->name, step);
        return;
    }
    running_8000 = true;
    wifi_set_state(WIFI_READY, "%s is ready. Press Scan to look for networks.", chip->name);
}

int iwl8000_scan(void)
{
    if (!running_8000)
        return -1;
    static uint8_t request[0x694];
    memset(request, 0, sizeof(request));
    put32(request + 0x08, 6);
    put16(request + 0x0c, 0x2004);
    request[0x10] = 10;
    request[0x11] = 110;
    request[0x12] = 44;
    request[0x13] = 2;
    request[0x14] = 10;
    put16(request + 0x16, 300);
    put32(request + 0x28, 6);
    request[0x2c] = 0;
    request[0x2d] = (uint8_t)sizeof(scan_channels);
    for (size_t i = 0; i < sizeof(scan_channels); i++) {
        uint8_t *entry = request + 0x30 + i * 8;
        put32(entry, 1);
        entry[4] = scan_channels[i];
        entry[5] = 1;
    }
    request[0x1d2] = 1;
    uint8_t *buffer = request + 0x1ec;
    static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    buffer[0] = 0x40;
    memcpy(buffer + 4, broadcast, 6);
    memcpy(buffer + 10, mac_address, 6);
    memcpy(buffer + 16, broadcast, 6);
    static const uint8_t low_band[] = { 0x01, 0x08, 0x02, 0x04, 0x0b, 0x16, 0x0c, 0x12, 0x18,
                                        0x24, 0x32, 0x04, 0x30, 0x48, 0x60, 0x6c };
    static const uint8_t high_band[] = { 0x01, 0x08, 0x0c, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6c };
    memcpy(buffer + 26, low_band, sizeof(low_band));
    memcpy(buffer + 26 + sizeof(low_band), high_band, sizeof(high_band));
    put16(request + 0x1dc, 0);
    put16(request + 0x1de, 26);
    put16(request + 0x1e0, 26);
    put16(request + 0x1e2, (uint16_t)sizeof(low_band));
    put16(request + 0x1e4, (uint16_t)(26 + sizeof(low_band)));
    put16(request + 0x1e6, (uint16_t)sizeof(high_band));
    put16(request + 0x1e8, (uint16_t)(26 + sizeof(low_band) + sizeof(high_band)));
    put16(request + 0x1ea, 0);
    scan_done = false;
    rx_phy_valid = false;
    last_error[0] = 0;
    if (send_command(1, 0x0d, request, sizeof(request), 0, 0, 1000) < 0) {
        wifi_set_state(WIFI_READY, "%s could not start a scan%s%s", chip->name, last_error[0] ? ": " : "",
                       last_error);
        return -1;
    }
    wifi_set_state(WIFI_SCANNING, "Scanning for networks...");
    return 0;
}

void iwl8000_poll(void)
{
    if (!running_8000)
        return;
    bool was_scanning = !scan_done;
    rx_poll();
    if (was_scanning && scan_done)
        wifi_scan_finished();
}

bool iwl_probe(void)
{
    uint32_t ids[sizeof(chips) / sizeof(chips[0])];
    for (size_t i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
        ids[i] = 0x8086u << 16 | chips[i].device;
    struct pci_device *dev = pci_find_id(ids, sizeof(ids) / sizeof(ids[0]));
    if (!dev)
        return false;
    for (size_t i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
        if (chips[i].device == dev->device)
            chip = &chips[i];
    wifi_set_chip(chip->name);
    device_add("pci wifi: %s", chip->name);
    if (chip->family != FAMILY_GEN3 && chip->family != FAMILY_8000) {
        wifi_set_state(WIFI_UNSUPPORTED, "%s found. This chip is not supported yet.", chip->name);
        return true;
    }
    found_device = dev;
    wifi_set_state(WIFI_STOPPED, "%s found. Press Start to turn it on.", chip->name);
    return true;
}

void iwl_start(void)
{
    if (!found_device)
        return;
    section_count = 0;
    iml = 0;
    rx_read = 0;
    failed_section = -1;
    load_error[0] = 0;
    wifi_set_state(WIFI_STARTING, "Starting %s", chip->name);
    if (chip->family == FAMILY_GEN3)
        boot_gen3(found_device);
    else
        boot_8000(found_device);
}

int iwl_scan(void)
{
    if (chip && chip->family == FAMILY_8000)
        return iwl8000_scan();
    return -1;
}

void iwl_poll(void)
{
    if (chip && chip->family == FAMILY_8000)
        iwl8000_poll();
}

int iwl_connect(const char *ssid, const char *password)
{
    (void)ssid;
    (void)password;
    return -1;
}
