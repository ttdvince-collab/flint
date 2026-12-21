#include "kernel.h"
#include "wpa.h"
#include "dot11.h"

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
    FAMILY_7000,
    FAMILY_9000,
    FAMILY_8000,
    FAMILY_GEN2,
    FAMILY_GEN3
};

struct chip {
    uint16_t device;
    int family;
    const char *name;
    const char *firmware;
    uint16_t latency;
    bool integrated;
    bool shared_clock;
};

static const struct chip chips[] = {
    { 0x2725, FAMILY_GEN3, "Intel Wi-Fi 6E AX210", "system/firmware/iwlwifi-ty-a0-gf-a0-89.ucode", 0, false, false },
    { 0x51f0, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode", 0, false, false },
    { 0x51f1, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode", 0, false, false },
    { 0x54f0, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode", 0, false, false },
    { 0x7a70, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode", 0, false, false },
    { 0x7af0, FAMILY_GEN3, "Intel Wi-Fi 6E AX211", "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode", 0, false, false },
    { 0x7e40, FAMILY_OLD, "Intel Wi-Fi 6E AX211 (Meteor Lake)", 0, 0, false, false },
    { 0x2723, FAMILY_GEN2, "Intel Wi-Fi 6 AX200", "system/firmware/iwlwifi-cc-a0-77.ucode", 0, false, false },
    { 0x02f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0x06f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0x34f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0x3df0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0x43f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0x4df0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0xa0f0, FAMILY_GEN2, "Intel Wi-Fi 6 AX201", 0, 0, false, false },
    { 0x2526, FAMILY_9000, "Intel Wireless-AC 9260", "system/firmware/iwlwifi-9260-th-b0-jf-b0-46.ucode", 0, false, false },
    { 0x271b, FAMILY_9000, "Intel Wireless-AC 9162", "system/firmware/iwlwifi-9260-th-b0-jf-b0-46.ucode", 0, false, false },
    { 0x271c, FAMILY_9000, "Intel Wireless-AC 9260", "system/firmware/iwlwifi-9260-th-b0-jf-b0-46.ucode", 0, false, false },
    { 0x9df0, FAMILY_9000, "Intel Wireless-AC 9560", "system/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode", 650, true, false },
    { 0xa370, FAMILY_9000, "Intel Wireless-AC 9560", "system/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode", 650, true, false },
    { 0x30dc, FAMILY_9000, "Intel Wireless-AC 9560", "system/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode", 2820, true, false },
    { 0x31dc, FAMILY_9000, "Intel Wireless-AC 9560", "system/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode", 670, true,
      true },
    { 0x24fd, FAMILY_8000, "Intel Wireless-AC 8265", "system/firmware/iwlwifi-8265-36.ucode", 0, false, false },
    { 0x24f3, FAMILY_8000, "Intel Wireless-AC 8260", "system/firmware/iwlwifi-8000C-36.ucode", 0, false, false },
    { 0x08b1, FAMILY_7000, "Intel Wireless 7260", "system/firmware/iwlwifi-7260-17.ucode", 0, false, false },
    { 0x08b2, FAMILY_7000, "Intel Wireless 7260", "system/firmware/iwlwifi-7260-17.ucode", 0, false, false },
    { 0x08b3, FAMILY_7000, "Intel Wireless 3160", "system/firmware/iwlwifi-3160-17.ucode", 0, false, false },
    { 0x08b4, FAMILY_7000, "Intel Wireless 3160", "system/firmware/iwlwifi-3160-17.ucode", 0, false, false },
    { 0x095a, FAMILY_7000, "Intel Wireless 7265", "system/firmware/iwlwifi-7265-17.ucode", 0, false, false },
    { 0x095b, FAMILY_7000, "Intel Wireless 7265", "system/firmware/iwlwifi-7265-17.ucode", 0, false, false },
    { 0x3165, FAMILY_7000, "Intel Wireless 3165", "system/firmware/iwlwifi-7265D-29.ucode", 0, false, false },
    { 0x3166, FAMILY_7000, "Intel Wireless 3165", "system/firmware/iwlwifi-7265D-29.ucode", 0, false, false },
    { 0x24fb, FAMILY_7000, "Intel Wireless 3168", "system/firmware/iwlwifi-3168-29.ucode", 0, false, false },
    { 0x272b, FAMILY_OLD, "Intel Wi-Fi 7 BE200", 0, 0, false, false },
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
    uint32_t mask = chip && chip->family == FAMILY_GEN3 ? 0x00ffffff : 0x000fffff;
    write32(HBUS_TARG_PRPH_RADDR, (address & mask) | (3u << 24));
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

static uint32_t fw_phy_sku;
static uint32_t fw_calib[2][2];
static bool fw_has_calib[2];
static uint32_t fw_api[4];
static uint32_t fw_capa[4];
static uint32_t fw_paging;
static uint32_t fw_scan_channels;

static bool fw_capable(int bit)
{
    return (fw_capa[bit / 32] >> (bit % 32)) & 1;
}

static void parse_extras(uint32_t type, const uint8_t *value, uint32_t length)
{
    if (type == 22 && length >= 12) {
        uint32_t image = le32(value);
        if (image <= 1) {
            fw_calib[image][0] = le32(value + 4);
            fw_calib[image][1] = le32(value + 8);
            fw_has_calib[image] = true;
        }
    } else if (type == 23 && length >= 4) {
        fw_phy_sku = le32(value);
    } else if (type == 29 && length >= 8 && le32(value) < 4) {
        fw_api[le32(value)] = le32(value + 4);
    } else if (type == 30 && length >= 8 && le32(value) < 4) {
        fw_capa[le32(value)] = le32(value + 4);
    } else if (type == 31 && length >= 4) {
        fw_scan_channels = le32(value);
    } else if (type == 32 && length >= 4) {
        fw_paging = le32(value);
    }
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
        } else {
            parse_extras(type, value, length);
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


static int log2_of(int value)
{
    int result = 0;
    while ((1 << (result + 1)) <= value)
        result++;
    return result;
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
static struct dma data_ring;
static struct dma mgmt_ring;
static struct dma data_slots;
static struct dma mgmt_slots;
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
static char last_error[96];
static uint32_t lmac_error_table;
static uint32_t umac_error_table;
static uint8_t last_group;
static uint8_t last_command;
static bool crash_reported;

static uint32_t read_sram(uint32_t address)
{
    uint32_t value = 0;
    if (grab_access()) {
        write32(0x40c, address);
        value = read32(0x41c);
    }
    release_access();
    return value;
}

static void report_crash(void)
{
    if (crash_reported)
        return;
    crash_reported = true;
    uint32_t lmac_id = 0, lmac_pc = 0, lmac_data = 0, umac_id = 0, umac_data = 0;
    if (lmac_error_table >= 0x400000 && lmac_error_table < 0x1000000) {
        lmac_id = read_sram(lmac_error_table + 4);
        lmac_pc = read_sram(lmac_error_table + 20);
        lmac_data = read_sram(lmac_error_table + 28);
    }
    if (umac_error_table >= 0x400000 && umac_error_table < 0x1000000) {
        umac_id = read_sram(umac_error_table + 4);
        umac_data = read_sram(umac_error_table + 24);
    }
    format(last_error, sizeof(last_error), "firmware crashed on command %x/%x: lmac %x at %x data %x, umac %x data %x",
           last_group, last_command, lmac_id, lmac_pc, lmac_data, umac_id, umac_data);
    kprintf("wifi: %s (tables %x %x)\n", last_error, lmac_error_table, umac_error_table);
}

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

#define BSS_MAX 32
#define DATA_QUEUE 4
#define MGMT_QUEUE 5
#define TX_SLOTS 64
#define TX_SLOT_BYTES 4096
#define RX_FRAMES 32
#define RX_FRAME_BYTES 2048

struct bss {
    bool used;
    char ssid[33];
    uint8_t bssid[6];
    int channel;
    int signal;
    uint16_t capability;
    uint16_t interval;
    bool secure;
    bool psk;
    bool protection;
    uint8_t rates[10];
    uint8_t extended[34];
    uint8_t dtim_period;
    uint8_t dtim_count;
    uint64_t tsf;
    uint32_t device_time;
    bool ht;
    int streams;
    uint16_t ht_info;
    uint8_t ampdu;
    int ht_protection;
    bool wmm;
    uint8_t wmm_ac[4][4];
};

static struct bss bss_list[BSS_MAX];
static bool scanning;
static bool joining;
static struct bss joined;
static uint8_t rx_queue[RX_FRAMES][RX_FRAME_BYTES];
static uint16_t rx_queue_length[RX_FRAMES];
static volatile int rx_queue_head;
static volatile int rx_queue_tail;
static uint8_t eapol_buffer[512];
static volatile size_t eapol_length;
static volatile int auth_status = -1;
static volatile int assoc_status = -1;
static volatile uint16_t assoc_id;
static volatile int kicked_reason = -1;
static volatile bool te_started;
static uint32_t te_uid;
static int tx_write_index[2];
static volatile int tx_read_index[2];
static volatile int tx_last_status[2];
static bool connected_data;
static uint8_t addba_request[9];
static volatile bool addba_pending;
static uint16_t qos_sequence;
static volatile bool iwl_busy;
static bool mld_mode;
static bool mld_gen3;
static uint8_t cmd_version;
static int mld_send_command(uint8_t group, uint8_t command, const void *payload, size_t length, void *response,
                            size_t max, int timeout_ms);
static void mld_rx_poll(void);
static void mld_group_packet(uint8_t group, uint8_t command, const uint8_t *payload, size_t length);
static void mld_tx_response(const uint8_t *payload, size_t length);
static int mld_tx(int slot, const uint8_t *header, size_t header_length, const uint8_t *body, size_t body_length,
                  bool encrypt);
static int mld_mac_context(bool with_bssid, bool associated);
static int mld_station(bool modify, uint16_t aid);
static bool mld_queues(void);
static void mld_rate_table(void);
static void mld_protect(void);
static void mld_teardown(void);
static void mld_finish_association(void);
static int mld_key(uint16_t flags, const uint8_t *key);
static bool mld_phy_link(void);
static size_t mld_scan_request(uint8_t *r);

static uint16_t ie_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static void record_bss(const uint8_t *frame, size_t bytes)
{
    const uint8_t *body = frame + 24;
    size_t length = bytes - 24;
    struct wpa_network network;
    if (!wpa_parse_beacon(body, length, &network) || !network.ssid[0])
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
    struct bss *entry = 0;
    for (int i = 0; i < BSS_MAX && !entry; i++)
        if (bss_list[i].used && !memcmp(bss_list[i].bssid, frame + 16, 6))
            entry = &bss_list[i];
    if (!entry) {
        for (int i = 0; i < BSS_MAX && !entry; i++)
            if (!bss_list[i].used)
                entry = &bss_list[i];
        if (!entry) {
            entry = &bss_list[0];
            for (int i = 1; i < BSS_MAX; i++)
                if (bss_list[i].signal < entry->signal)
                    entry = &bss_list[i];
        }
        memset(entry, 0, sizeof(*entry));
        entry->used = true;
        memcpy(entry->bssid, frame + 16, 6);
    }
    str_copy(entry->ssid, network.ssid, sizeof(entry->ssid));
    entry->channel = channel;
    entry->signal = signal;
    entry->secure = network.secure;
    entry->psk = network.wpa2_psk;
    memcpy(&entry->tsf, body, 8);
    entry->device_time = le32(rx_phy + 4);
    entry->interval = ie_le16(body + 8);
    entry->capability = ie_le16(body + 10);
    for (size_t offset = 12; offset + 2 <= length;) {
        uint8_t id = body[offset];
        uint8_t size = body[offset + 1];
        if (offset + 2 + size > length)
            break;
        const uint8_t *value = body + offset + 2;
        if (id == 1 && size <= 8) {
            memcpy(entry->rates, body + offset, 2u + size);
        } else if (id == 50 && size <= 32) {
            memcpy(entry->extended, body + offset, 2u + size);
        } else if (id == 42 && size >= 1) {
            entry->protection = (value[0] & 2) != 0;
        } else if (id == 5 && size >= 2) {
            entry->dtim_count = value[0];
            entry->dtim_period = value[1];
        } else if (id == 45 && size >= 26) {
            entry->ht = true;
            entry->ht_info = ie_le16(value);
            entry->ampdu = value[2];
            entry->streams = value[4] ? 2 : 1;
        } else if (id == 61 && size >= 22) {
            entry->ht_protection = value[2] & 3;
        } else if (id == 0xdd && size >= 24 && value[0] == 0x00 && value[1] == 0x50 && value[2] == 0xf2 &&
                   value[3] == 2 && value[4] == 1) {
            entry->wmm = true;
            for (int ac = 0; ac < 4; ac++)
                memcpy(entry->wmm_ac[ac], value + 8 + ac * 4, 4);
        }
        offset += 2u + size;
    }
    if (joining && !memcmp(entry->bssid, joined.bssid, 6)) {
        joined.tsf = entry->tsf;
        joined.device_time = entry->device_time;
        joined.dtim_count = entry->dtim_count;
        if (entry->dtim_period)
            joined.dtim_period = entry->dtim_period;
    }
    if (scanning)
        wifi_add_network(network.ssid, signal, network.secure, channel);
}

static void queue_rx_frame(const uint8_t *frame, size_t length)
{
    int next = (rx_queue_head + 1) % RX_FRAMES;
    if (next == rx_queue_tail || length > RX_FRAME_BYTES)
        return;
    memcpy(rx_queue[rx_queue_head], frame, length);
    rx_queue_length[rx_queue_head] = (uint16_t)length;
    rx_queue_head = next;
}

static void handle_mpdu(const uint8_t *payload, size_t length)
{
    if (length < 8 || !rx_phy_valid)
        return;
    size_t bytes = le16(payload);
    if (4 + bytes + 4 > length || bytes < 24)
        return;
    const uint8_t *frame = payload + 4;
    uint32_t status = le32(frame + bytes);
    if ((status & 3) != 3)
        return;
    uint16_t control = le16(frame);
    uint8_t kind = (uint8_t)(control & 0xfc);
    if ((kind == 0x80 || kind == 0x50) && bytes >= 36) {
        record_bss(frame, bytes);
        return;
    }
    if (!joining || (memcmp(frame + 16, joined.bssid, 6) && memcmp(frame + 10, joined.bssid, 6)))
        return;
    if (kind == 0xb0 && bytes >= 30) {
        if (le16(frame + 26) == 2)
            auth_status = le16(frame + 28);
        return;
    }
    if ((kind == 0x10 || kind == 0x30) && bytes >= 30) {
        assoc_id = le16(frame + 28) & 0x3fff;
        assoc_status = le16(frame + 26);
        return;
    }
    if ((kind == 0xc0 || kind == 0xa0) && bytes >= 26) {
        kicked_reason = le16(frame + 24);
        return;
    }
    if (kind == 0xd0 && bytes >= 33 && frame[24] == 3 && frame[25] == 0 && !addba_pending) {
        memcpy(addba_request, frame + 24, 9);
        addba_pending = true;
        return;
    }
    if ((control & 0x0c) != 0x08)
        return;
    bool protected_frame = (control & 0x4000) != 0;
    uint32_t security = (status >> 8) & 7;
    if (protected_frame && (security != 2 || !(status & 0x40)))
        return;
    static uint8_t ethernet[RX_FRAME_BYTES];
    if ((control & 0x0080) && bytes >= 26 && (frame[24] & 0x80)) {
        size_t at = 26 + ((control & 0x8000) ? 4 : 0) + (protected_frame ? 8 : 0);
        size_t limit = protected_frame && bytes >= 8 ? bytes - 8 : bytes;
        while (at + 14 + 8 <= limit) {
            const uint8_t *sub = frame + at;
            size_t length = (size_t)sub[12] << 8 | sub[13];
            if (at + 14 + length > limit || length < 8)
                break;
            const uint8_t *body = sub + 14;
            if (body[0] == 0xaa && body[1] == 0xaa && body[2] == 0x03 && length - 6 + 12 <= sizeof(ethernet)) {
                memcpy(ethernet, sub, 12);
                memcpy(ethernet + 12, body + 6, length - 6);
                size_t frame_length = 12 + length - 6;
                if (ethernet[12] == 0x88 && ethernet[13] == 0x8e) {
                    if (frame_length - 14 <= sizeof(eapol_buffer) && !eapol_length) {
                        memcpy(eapol_buffer, ethernet + 14, frame_length - 14);
                        eapol_length = frame_length - 14;
                    }
                } else if (connected_data) {
                    queue_rx_frame(ethernet, frame_length);
                }
            }
            at += (14 + length + 3) & ~(size_t)3;
        }
        return;
    }
    size_t size = dot11_to_ethernet(ethernet, sizeof(ethernet), frame, bytes, protected_frame ? 8 : 0);
    if (size < 14)
        return;
    if (ethernet[12] == 0x88 && ethernet[13] == 0x8e) {
        if (size - 14 <= sizeof(eapol_buffer) && !eapol_length) {
            memcpy(eapol_buffer, ethernet + 14, size - 14);
            eapol_length = size - 14;
        }
        return;
    }
    if (connected_data)
        queue_rx_frame(ethernet, size);
}

static void handle_tx_response(const uint8_t *payload, size_t length, uint16_t sequence)
{
    int queue = (sequence >> 8) & 0x1f;
    if (queue != DATA_QUEUE && queue != MGMT_QUEUE)
        return;
    if (length < 0x28)
        return;
    int count = payload[0] ? payload[0] : 1;
    if (0x24u + 4u * (size_t)count + 4 > length)
        return;
    int slot = queue - DATA_QUEUE;
    tx_last_status[slot] = le16(payload + 0x24) & 0xff;
    tx_read_index[slot] = (int)(le32(payload + 0x24 + 4 * count) & 0xff);
}

static void handle_mpdu_mq(const uint8_t *payload, size_t length);
static uint32_t alive_sku[3];

static void handle_packet(const uint8_t *packet, size_t payload_length)
{
    uint8_t command = packet[4];
    uint16_t sequence = le16(packet + 6);
    const uint8_t *payload = packet + 8;
    if (!(sequence & 0x8000) && ((sequence >> 8) & 0x1f) == 0 && wait_index == (sequence & 0xff) &&
        !(mld_mode && (command == 0xc1 || command == 0x1c))) {
        size_t take = payload_length < response_max ? payload_length : response_max;
        if (response_buffer && take)
            memcpy(response_buffer, payload, take);
        response_length = payload_length;
        response_ready = true;
    }
    if (mld_mode && packet[5] != 0) {
        mld_group_packet(packet[5], command, payload, payload_length);
        return;
    }
    switch (command) {
    case 0x01:
        alive_seen = true;
        alive_status = payload_length >= 2 ? le16(payload) : 0;
        if (mld_mode && payload_length >= 0x80) {
            lmac_error_table = le32(payload + 0x14);
            umac_error_table = le32(payload + 0x6c) & ~0xc0000000u;
            for (int i = 0; i < 3; i++)
                alive_sku[i] = le32(payload + 0x74 + 4 * i);
        } else if (payload_length >= 68) {
            lmac_error_table = le32(payload + 20);
            umac_error_table = le32(payload + 0x3c);
        }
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
        if (chip->family == FAMILY_9000 || mld_mode)
            handle_mpdu_mq(payload, payload_length);
        else
            handle_mpdu(payload, payload_length);
        break;
    case 0x1c:
        if (mld_mode)
            mld_tx_response(payload, payload_length);
        else
            handle_tx_response(payload, payload_length, sequence);
        break;
    case 0x29:
        if (!(sequence & 0x8000) && payload_length >= 12)
            te_uid = le32(payload + 8);
        break;
    case 0x2a:
        if (payload_length >= 24 && le32(payload + 8) == te_uid && (le32(payload + 0x10) & 1) &&
            le32(payload + 0x14) == 1)
            te_started = true;
        break;
    case 0x0f:
    case 0x6d:
        if (sequence & 0x8000) {
            scan_done = true;
            scanning = false;
        }
        break;
    default:
        break;
    }
}

#define MQ_RBDS 512

static struct dma mq_free;
static struct dma mq_used;
static struct dma mq_status;
static struct dma mq_buffers[MQ_RBDS];
static int mq_read;
static int mq_write;
static uint8_t mq_frame[4200];

static void handle_mpdu(const uint8_t *payload, size_t length);

static size_t desc_size = 0x30;
static size_t desc_energy = 0x20;
static size_t desc_channel = 0x22;
static size_t desc_gp2 = 0x24;

static void handle_mpdu_mq(const uint8_t *payload, size_t length)
{
    if (length < desc_size)
        return;
    size_t mpdu = le16(payload);
    uint8_t flags1 = payload[2];
    uint8_t flags2 = payload[3];
    uint32_t status = le32(payload + 0x0c);
    size_t header = (size_t)(flags2 & 0x1f) * 2;
    if (desc_size + mpdu > length || mpdu < 24 || mpdu + 8 > sizeof(mq_frame))
        return;
    const uint8_t *frame = payload + desc_size;
    size_t mic = (size_t)((flags1 >> 4) & 15) << 1;
    size_t total = mpdu;
    uint16_t control = le16(frame);
    bool protected_frame = (control & 0x4000) != 0 && ((status >> 8) & 7) != 0;
    uint8_t *out = mq_frame + 4;
    if (flags2 & 0x20) {
        size_t before = header + (protected_frame ? 8 : 0);
        if (before > total || total < 2)
            return;
        memcpy(out, frame, before);
        memcpy(out + before, frame + before + 2, total - before - 2);
        total -= 2;
    } else {
        memcpy(out, frame, total);
    }
    if (total > mic + 24)
        total -= mic;
    if ((flags2 & 0x40) && (control & 0x0080) && header >= 26) {
        out[24] &= 0x7f;
        for (int i = 0; i < 3 && chip->family == FAMILY_9000; i++) {
            uint8_t t = out[16 + i];
            out[16 + i] = out[21 - i];
            out[21 - i] = t;
        }
    }
    if (protected_frame)
        total += 8;
    put16(mq_frame, (uint16_t)total);
    put16(mq_frame + 2, 0);
    if (protected_frame)
        memset(out + total - 8, 0, 8);
    put32(out + total, status);
    memset(rx_phy, 0, sizeof(rx_phy));
    put32(rx_phy + 4, le32(payload + desc_gp2));
    put16(rx_phy + 0x16, payload[desc_channel]);
    put32(rx_phy + 0x1c, (uint32_t)payload[desc_energy] | (uint32_t)payload[desc_energy + 1] << 8);
    rx_phy_valid = true;
    handle_mpdu(mq_frame, 4 + total + 4);
}

static void rx_poll_mq(void)
{
    volatile uint16_t *closed = mq_status.virt;
    int count = (closed[0] & 0xfff) & (MQ_RBDS - 1);
    bool moved = false;
    uint32_t *used = mq_used.virt;
    uint64_t *free_ring = mq_free.virt;
    while (mq_read != count) {
        int vid = (int)(used[mq_read] & 0xfff);
        if (vid >= 1 && vid <= MQ_RBDS) {
            const uint8_t *rb = mq_buffers[vid - 1].virt;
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
            free_ring[mq_write] = (mq_buffers[vid - 1].phys & ~0xfffull) | (uint64_t)vid;
            mq_write = (mq_write + 1) & (MQ_RBDS - 1);
        }
        mq_read = (mq_read + 1) & (MQ_RBDS - 1);
        moved = true;
    }
    if (moved)
        write32(0x1c80, (uint32_t)mq_write & ~7u);
}

static bool setup_rx_mq(void)
{
    if (!alloc_once(&mq_free, MQ_RBDS * 8) || !alloc_once(&mq_used, MQ_RBDS * 4) || !alloc_once(&mq_status, PAGE_SIZE))
        return false;
    uint64_t *free_ring = mq_free.virt;
    for (int i = 0; i < MQ_RBDS; i++) {
        if (!alloc_once(&mq_buffers[i], PAGE_SIZE))
            return false;
        free_ring[i] = (mq_buffers[i].phys & ~0xfffull) | (uint64_t)(i + 1);
    }
    memset(mq_used.virt, 0, MQ_RBDS * 4);
    memset(mq_status.virt, 0, PAGE_SIZE);
    mq_read = 0;
    mq_write = MQ_RBDS - 1;
    if (!grab_access()) {
        release_access();
        return false;
    }
    release_access();
    write_prph_old(0xa09820, 0);
    write_prph_old(0xa0980c, 0);
    write_prph_old(0xa08000, (uint32_t)mq_free.phys);
    write_prph_old(0xa08004, (uint32_t)(mq_free.phys >> 32));
    write_prph_old(0xa08100, (uint32_t)mq_used.phys);
    write_prph_old(0xa08104, (uint32_t)(mq_used.phys >> 32));
    write_prph_old(0xa08200, (uint32_t)mq_status.phys);
    write_prph_old(0xa08204, (uint32_t)(mq_status.phys >> 32));
    write_prph_old(0xa08080, 0);
    write_prph_old(0xa080c0, 0);
    write_prph_old(0xa08180, 0);
    write_prph_old(0xa09820, 0x87940000);
    write_prph_old(0xa09800, chip->integrated ? 0x03 : 0x13);
    write_prph_old(0xa0980c, 0x00010001);
    *(volatile uint8_t *)(regs + 0x004) = 0x40;
    write32(0x1c80, (uint32_t)mq_write & ~7u);
    return true;
}

static void rx_poll(void)
{
    if (mld_mode) {
        mld_rx_poll();
        return;
    }
    if (chip->family == FAMILY_9000) {
        rx_poll_mq();
        return;
    }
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
    if (mld_mode)
        return mld_send_command(group, command, payload, length, response, max, timeout_ms);
    size_t header = group ? 8 : 4;
    if (header + length > CMD_SLOT_BYTES)
        return -1;
    int index = cmd_write;
    int slot = index & (CMD_SLOTS - 1);
    last_group = group;
    last_command = command;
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
            report_crash();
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
        if (read32(CSR_INT) & INT_SW_ERR) {
            report_crash();
            return false;
        }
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
        !alloc_once(&cmd_buffers, CMD_SLOTS * CMD_SLOT_BYTES) || !alloc_once(&bc_tables, 640 * 2 * LEGACY_QUEUES) ||
        !alloc_once(&data_ring, LEGACY_TFD_RING) || !alloc_once(&mgmt_ring, LEGACY_TFD_RING) ||
        !alloc_once(&data_slots, TX_SLOTS * TX_SLOT_BYTES) || !alloc_once(&mgmt_slots, TX_SLOTS * TX_SLOT_BYTES))
        return false;
    memset(cmd_ring.virt, 0, LEGACY_TFD_RING);
    memset(aux_ring.virt, 0, LEGACY_TFD_RING);
    cmd_write = 0;
    if (!write_prph_old(SCD_TXFACT, 0) || !write_direct(FH_KW_MEM_ADDR, (uint32_t)(keep_warm.phys >> 4)))
        return false;
    for (int queue = 0; queue < LEGACY_QUEUES; queue++) {
        uint64_t ring = queue == 0                ? cmd_ring.phys
                        : queue == 1          ? aux_ring.phys
                        : queue == DATA_QUEUE ? data_ring.phys
                        : queue == MGMT_QUEUE ? mgmt_ring.phys
                                              : legacy_tfd.phys;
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
    write_prph_old(0xa02e44, 0);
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
        if (chip->family != FAMILY_9000) {
            write32(FH_RCSR_CONFIG, 0);
            for (int waited = 0; waited < 1000 && !(read32(0x1c44) & 0x01000000); waited += 10)
                delay_us(10);
        }
    }
    release_access();
    if (chip->family == FAMILY_9000) {
        write_prph_old(0xa09820, 0);
        uint32_t idle = 0;
        for (int waited = 0; waited < 1000; waited += 10) {
            if (read_prph(0xa09808, &idle) && (idle & 0x80000000u))
                break;
            delay_us(10);
        }
    }
    set_bits(0x020, 0x200);
    poll(0x020, 0x100, 0x100, 100);
    set_bits(0x020, 0x80);
    delay_us(6000);
    clear_bits(CSR_GP_CNTRL, GP_INIT_DONE);
}

static void apm_7000(void)
{
    if (chip->device >= 0x08b1 && chip->device <= 0x08b4) {
        uint32_t clock = 0;
        read_prph(0xa04068, &clock);
        read_prph(0xa04068, &clock);
        write_prph_old(0xa04068, clock | 0x8);
        read_prph(0xa04068, &clock);
        read_prph(0xa04068, &clock);
    }
    write_prph_old(0x3004, 0x200);
    delay_us(20);
    uint32_t value = 0;
    if (read_prph(0x3010, &value))
        write_prph_old(0x3010, value | 0x800);
    write_prph_old(0x301c, 0x10000000);
    if (read_prph(0x300c, &value))
        write_prph_old(0x300c, value & ~0x03000000u);
    uint32_t sku = fw_phy_sku;
    uint32_t config = read32(CSR_HW_IF_CONFIG);
    config = (config & ~0xff0fu) | (hw_rev & 0xf) | (sku & 3) << 10 | ((sku >> 2) & 3) << 14 | ((sku >> 4) & 3) << 12 |
             0x200;
    write32(CSR_HW_IF_CONFIG, config);
    if (read_prph(0x300c, &value))
        write_prph_old(0x300c, value | 0x00400000);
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
    if (chip->family == FAMILY_7000) {
        set_bits(CSR_GIO_CHICKEN_BITS, 0x20000000);
        set_bits(0x03c, 0x2);
    }
    if (!power_up()) {
        format(step, step_size, "the chip did not power up");
        return false;
    }
    if (chip->family == FAMILY_7000)
        apm_7000();
    if (chip->family == FAMILY_9000)
        write_prph_old(0xa05c00, 0x01000000);
    set_bits(CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);
    bool rx_ready = chip->family == FAMILY_9000 ? setup_rx_mq() : setup_rx();
    if (!alloc_once(&chunk_buffer, FH_CHUNK_MAX) || !rx_ready || !setup_tx()) {
        format(step, step_size, "not enough memory");
        return false;
    }
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x400);
    write32(CSR_INT, 0xffffffff);
    write32(CSR_FH_INT_STATUS, 0xffffffff);
    write32(CSR_INT_MASK, INT_FH_TX);
    if (chip->family == FAMILY_7000) {
        for (int i = 0; i < section_count; i++) {
            if (sections[i].offset == SECTION_CPU_SEPARATOR || sections[i].offset == SECTION_PAGING_SEPARATOR)
                break;
            failed_section = i;
            if (!load_section(&sections[i])) {
                format(step, step_size, "firmware copy failed at section %d: %s", failed_section + 1, load_error);
                return false;
            }
        }
        alive_seen = false;
        write32(CSR_INT_MASK, INT_ALIVE | INT_SW_ERR | INT_HW_ERR);
        write32(0x020, 0);
    } else {
        write_prph_old(WFPM_GP2, 0x01010101);
        write_prph_old(RELEASE_CPU_RESET, 1u << 24);
        int index = 0;
        if (!load_cpu(1, &index) || !load_cpu(2, &index)) {
            format(step, step_size, "firmware copy failed at section %d: %s", failed_section + 1, load_error);
            return false;
        }
        alive_seen = false;
        write32(CSR_INT_MASK, INT_ALIVE | INT_SW_ERR | INT_HW_ERR);
    }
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
        format(step, step_size, "the firmware did not report in (status %x) %s", alive_status, last_error);
        return false;
    }
    if (!start_scheduler()) {
        format(step, step_size, "the transmit scheduler did not start");
        return false;
    }
    kprintf("wifi: firmware %s running\n", tlv == TLV_SEC_INIT ? "calibration image" : "main image");
    return true;
}

static bool valid_mac(const uint8_t *mac)
{
    bool zero = !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
    bool ones = (mac[0] & mac[1] & mac[2] & mac[3] & mac[4] & mac[5]) == 0xff;
    return !zero && !ones && !(mac[0] & 1);
}

static bool read_mac_csr(void)
{
    uint32_t pairs[2][2] = { { read32(0x388), read32(0x38c) }, { read32(0x380), read32(0x384) } };
    for (int k = 0; k < 2; k++) {
        uint32_t a0 = pairs[k][0], a1 = pairs[k][1];
        uint8_t mac[6] = { (uint8_t)(a0 >> 24), (uint8_t)(a0 >> 16), (uint8_t)(a0 >> 8),
                           (uint8_t)a0,         (uint8_t)(a1 >> 8),  (uint8_t)a1 };
        if (valid_mac(mac)) {
            memcpy(mac_address, mac, 6);
            return true;
        }
    }
    return false;
}

static bool read_mac_hw_section(void)
{
    uint8_t request[8] = { 0, 0, 0, 0, 0, 0, 0, 8 };
    static uint8_t reply[2056];
    int length = send_command(0, 0x88, request, sizeof(request), reply, sizeof(reply), 500);
    if (length < 8 + 0x30 || le16(reply + 6) != 0)
        return false;
    const uint8_t *b = reply + 8 + 0x2a;
    uint8_t mac[6] = { b[1], b[0], b[3], b[2], b[5], b[4] };
    if (!valid_mac(mac))
        return false;
    memcpy(mac_address, mac, 6);
    return true;
}

static bool read_mac(void)
{
    if (chip->family == FAMILY_9000)
        return read_mac_csr();
    if (chip->family == FAMILY_7000)
        return read_mac_hw_section();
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

static uint32_t tx_mask(void)
{
    uint32_t mask = fw_phy_sku ? (fw_phy_sku >> 16) & 0xf : 3;
    return mask ? mask : 1;
}

static uint32_t rx_mask(void)
{
    uint32_t mask = fw_phy_sku ? (fw_phy_sku >> 20) & 0xf : 3;
    return mask ? mask : 1;
}

static bool two_streams(void)
{
    return (tx_mask() & 3) == 3;
}

static bool send_phy_config(bool init)
{
    uint8_t phy[12];
    uint32_t sku = fw_phy_sku ? fw_phy_sku : 0x00330018;
    if (chip->shared_clock)
        sku |= 0x80000000u;
    put32(phy, sku);
    int image = init ? 1 : 0;
    if (fw_has_calib[image]) {
        put32(phy + 4, fw_calib[image][0]);
        put32(phy + 8, fw_calib[image][1]);
    } else {
        put32(phy + 4, init ? 0x1b8e00dbu : 0x088e10dbu);
        put32(phy + 8, init ? 0 : 0x0b02909bu);
    }
    return send_command(0, 0x6a, phy, sizeof(phy), 0, 0, 500) >= 0;
}

static void send_coex(void)
{
    uint8_t coex[8];
    put32(coex, 1);
    put32(coex + 4, 0x15);
    send_command(0, 0x9b, coex, sizeof(coex), 0, 0, 500);
}

static bool run_calibration(char *step, size_t step_size)
{
    uint8_t antennas[4] = { (uint8_t)tx_mask(), 0, 0, 0 };
    if (chip->family == FAMILY_7000)
        send_coex();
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
        format(step, step_size, "calibration did not finish (%d results) %s", phy_count, last_error);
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
    uint8_t antennas[4] = { (uint8_t)tx_mask(), 0, 0, 0 };
    if ((fw_paging && !send_paging(step, step_size)) ||
        !command_ok("antenna setup", step, step_size, send_command(0, 0x98, antennas, 4, 0, 0, 500)) ||
        !send_phy_db(step, step_size))
        return false;
    if (!send_phy_config(false)) {
        format(step, step_size, "radio setup got no answer %s", last_error);
        return false;
    }
    send_coex();
    if (chip->family == FAMILY_9000) {
        uint8_t soc[8];
        put32(soc, chip->integrated ? 0 : 1);
        put32(soc + 4, chip->latency);
        send_command(2, 0x01, soc, sizeof(soc), 0, 0, 500);
    }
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
    size_t station_size = chip->family == FAMILY_7000 ? 0x2c : sizeof(station);
    int length = send_command(0, 0x18, station, station_size, reply, sizeof(reply), 500);
    if (!command_ok("scan station", step, step_size, length))
        return false;
    uint8_t power[4] = { 0, 0, 0, 0 };
    send_command(0, 0x77, power, sizeof(power), 0, 0, 500);
    if (fw_capable(1)) {
        uint8_t mcc[28];
        memset(mcc, 0, sizeof(mcc));
        put16(mcc, 0x5a5a);
        mcc[2] = 0x10;
        uint8_t mcc_reply[256];
        if (!command_ok("region setup", step, step_size,
                        send_command(0, 0xc8, mcc, sizeof(mcc), mcc_reply, sizeof(mcc_reply), 1000)))
            return false;
        kprintf("wifi: region %c%c\n", mcc_reply[5] ? mcc_reply[5] : '0', mcc_reply[4] ? mcc_reply[4] : '0');
    }
    uint8_t config[36 + SCAN_CHANNELS];
    memset(config, 0, sizeof(config));
    put32(config, 0x0002ef09u | (uint32_t)sizeof(scan_channels) << 26);
    put32(config + 4, tx_mask());
    put32(config + 8, rx_mask());
    put32(config + 12, 0x0fff0fff);
    config[0x18] = 10;
    config[0x19] = 110;
    config[0x1a] = 44;
    config[0x1b] = 90;
    memcpy(config + 0x1c, mac_address, 6);
    config[0x22] = 1;
    config[0x23] = 0x0f;
    memcpy(config + 0x24, scan_channels, sizeof(scan_channels));
    if (fw_capable(2) &&
        !command_ok("scan setup", step, step_size, send_command(1, 0x0c, config, sizeof(config), 0, 0, 500)))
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

static const char *pick_firmware(void)
{
    if ((chip->device == 0x095a || chip->device == 0x095b) && (hw_rev & 0xfff0) == 0x210)
        return "system/firmware/iwlwifi-7265D-29.ucode";
    if (chip->family == FAMILY_9000) {
        uint32_t mac = (hw_rev & 0xfff0) >> 4;
        if (mac == 0x31)
            return "system/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode";
        if (mac == 0x32)
            return "system/firmware/iwlwifi-9260-th-b0-jf-b0-46.ucode";
    }
    return chip->firmware;
}

static void clear_persistence(void)
{
    uint32_t hpm = 0;
    if (!read_prph(0xa03440, &hpm) || hpm == 0xffffffffu || (hpm & ~0xfu) == 0xa5a5a5a0u || !(hpm & 0x1000))
        return;
    uint32_t wfpm = 0;
    if (read_prph(0xa04ce0, &wfpm) && (wfpm & 0x1000))
        return;
    write_prph_old(0xa03440, hpm & ~0x1000u);
}

static void boot_8000(const struct pci_device *dev)
{
    running_8000 = false;
    last_error[0] = 0;
    crash_reported = false;
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x6);
    regs = pci_map_bar(dev, 0, 0x2000);
    if (!regs) {
        wifi_set_state(WIFI_FAILED, "%s found, but its registers could not be mapped", chip->name);
        return;
    }
    hw_rev = read32(CSR_HW_REV);
    const char *firmware = pick_firmware();
    struct file_node *file = firmware ? fs_find(firmware) : 0;
    if (!file) {
        wifi_set_state(WIFI_FAILED, "%s found, but its firmware file is missing", chip->name);
        return;
    }
    fw_data = file->data;
    fw_size = file->size;
    memset(fw_capa, 0, sizeof(fw_capa));
    memset(fw_api, 0, sizeof(fw_api));
    memset(fw_has_calib, 0, sizeof(fw_has_calib));
    fw_phy_sku = 0;
    fw_paging = 0;
    fw_scan_channels = 0;
    kprintf("wifi: %s hardware revision %x, firmware %s\n", chip->name, hw_rev, firmware + 16);
    if (chip->family == FAMILY_9000)
        clear_persistence();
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

static void build_probe(uint8_t *request, size_t header_at)
{
    uint8_t *buffer = request + header_at + 16;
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
    uint8_t *h = request + header_at;
    put16(h + 0, 0);
    put16(h + 2, 26);
    put16(h + 4, 26);
    put16(h + 6, (uint16_t)sizeof(low_band));
    put16(h + 8, (uint16_t)(26 + sizeof(low_band)));
    put16(h + 10, (uint16_t)sizeof(high_band));
    put16(h + 12, (uint16_t)(26 + sizeof(low_band) + sizeof(high_band)));
    put16(h + 14, 0);
}

static int scan_umac(uint8_t *request, size_t *size)
{
    bool v8 = chip->family == FAMILY_9000;
    *size = v8 ? 0x698 : 0x694;
    memset(request, 0, *size);
    put32(request + 0x08, 6);
    put16(request + 0x0c, 0x2004);
    request[0x10] = 10;
    if (v8) {
        request[0x13] = 2;
        request[0x14] = 10;
        request[0x15] = 0x02;
        put16(request + 0x16, 300);
        put32(request + 0x28, 6);
        request[0x2c] = 110;
    } else {
        request[0x11] = 110;
        request[0x12] = 44;
        request[0x13] = 2;
        request[0x14] = 10;
        put16(request + 0x16, 300);
        put32(request + 0x28, 6);
    }
    size_t channels_at = v8 ? 0x30 : 0x2c;
    request[channels_at] = 0;
    request[channels_at + 1] = (uint8_t)sizeof(scan_channels);
    for (size_t i = 0; i < sizeof(scan_channels); i++) {
        uint8_t *entry = request + channels_at + 4 + i * 8;
        put32(entry, 1);
        entry[4] = scan_channels[i];
        entry[5] = 1;
    }
    size_t tail = v8 ? 0x1d4 : 0x1d0;
    request[tail + 2] = 1;
    build_probe(request, tail + 0x0c);
    return 1;
}

static int scan_lmac(uint8_t *request, size_t *size)
{
    *size = 0x6ec;
    memset(request, 0, *size);
    uint32_t ant = rx_mask();
    request[0x04] = (uint8_t)sizeof(scan_channels);
    request[0x05] = 10;
    request[0x06] = 110;
    request[0x07] = 44;
    request[0x08] = 90;
    put16(request + 0x0a, (uint16_t)((ant << 1) | (ant << 7) | (ant << 4) | 1));
    put32(request + 0x0c, 0x81);
    put32(request + 0x18, 1);
    put32(request + 0x1c, 0x44);
    put32(request + 0x20, 0x3000);
    put32(request + 0x24, 0x420a);
    request[0x28] = 1;
    put32(request + 0x2c, 0x3000);
    put32(request + 0x30, 0x400d);
    request[0x34] = 1;
    put32(request + 0x2e0, 6);
    put32(request + 0x2e4, 1);
    request[0x2ee] = 1;
    request[0x2ef] = 1;
    for (size_t i = 0; i < sizeof(scan_channels); i++) {
        uint8_t *entry = request + 0x2fc + i * 0x0c;
        put32(entry, 0x10000002);
        put16(entry + 4, scan_channels[i]);
        put16(entry + 6, 1);
    }
    build_probe(request, 0x4dc);
    return 0;
}

int iwl8000_scan(void)
{
    if (!running_8000)
        return -1;
    static uint8_t request[0x700];
    size_t size = 0;
    bool umac = fw_capable(2);
    if (mld_mode) {
        static uint8_t big[0x800];
        size = mld_scan_request(big);
        scan_done = false;
        scanning = true;
        rx_phy_valid = false;
        last_error[0] = 0;
        iwl_busy = true;
        int sent = send_command(1, 0x0d, big, size, 0, 0, 1000);
        iwl_busy = false;
        if (sent < 0) {
            scanning = false;
            wifi_set_state(WIFI_READY, "%s could not start a scan%s%s", chip->name, last_error[0] ? ": " : "",
                           last_error);
            return -1;
        }
        wifi_set_state(WIFI_SCANNING, "Scanning for networks...");
        return 0;
    }
    if (umac)
        scan_umac(request, &size);
    else
        scan_lmac(request, &size);
    scan_done = false;
    scanning = true;
    rx_phy_valid = false;
    last_error[0] = 0;
    iwl_busy = true;
    int sent = umac ? send_command(1, 0x0d, request, size, 0, 0, 1000) : send_command(0, 0x51, request, size, 0, 0, 1000);
    iwl_busy = false;
    if (sent < 0) {
        scanning = false;
        wifi_set_state(WIFI_READY, "%s could not start a scan%s%s", chip->name, last_error[0] ? ": " : "",
                       last_error);
        return -1;
    }
    wifi_set_state(WIFI_SCANNING, "Scanning for networks...");
    return 0;
}

enum link_state {
    LINK_IDLE,
    LINK_WAIT_SLOT,
    LINK_AUTH,
    LINK_ASSOC,
    LINK_HANDSHAKE,
    LINK_KEYS,
    LINK_UP,
};

static enum link_state link_state;
static uint64_t link_deadline;
static int link_tries;
static bool phy_added;
static bool station_added;
static bool keys_installed;
static int key_msg4_index;
static int gtk_offset;
static int gtk_installed_index = -1;
static uint64_t tx_pn;
static struct wpa_session session;
static char link_password[64];
static uint8_t gtk_rsc[8];
static bool net_attached;
static bool address_shown;

static bool high_band(void)
{
    return joined.channel > 14;
}

static int rate_code(int rate, bool *cck)
{
    *cck = false;
    switch (rate) {
    case 2: *cck = true; return 10;
    case 4: *cck = true; return 20;
    case 11: *cck = true; return 55;
    case 22: *cck = true; return 110;
    case 12: return 13;
    case 18: return 15;
    case 24: return 5;
    case 36: return 7;
    case 48: return 9;
    case 72: return 11;
    case 96: return 1;
    case 108: return 3;
    default: return -1;
    }
}

static uint32_t rate_flags(int rate)
{
    bool cck;
    int code = rate_code(rate, &cck);
    if (code < 0)
        return high_band() ? 0x400d : 0x420a;
    return 0x4000u | (uint32_t)code | (cck ? 0x200u : 0);
}

static int lowest_basic_rate(void)
{
    int lowest = 0;
    const uint8_t *lists[2] = { joined.rates, joined.extended };
    for (int l = 0; l < 2; l++) {
        const uint8_t *ie = lists[l];
        for (int i = 0; i < ie[1]; i++) {
            int rate = ie[2 + i] & 0x7f;
            bool cck;
            if ((ie[2 + i] & 0x80) && rate_code(rate, &cck) >= 0 && (!high_band() || !cck) &&
                (!lowest || rate < lowest))
                lowest = rate;
        }
    }
    if (!lowest)
        lowest = high_band() ? 12 : 2;
    return lowest;
}

static void ack_rates(uint32_t *cck_bits, uint32_t *ofdm_bits)
{
    static const int cck_rates[4] = { 2, 4, 11, 22 };
    static const int ofdm_rates[8] = { 12, 18, 24, 36, 48, 72, 96, 108 };
    uint32_t cck = 0, ofdm = 0;
    const uint8_t *lists[2] = { joined.rates, joined.extended };
    for (int l = 0; l < 2; l++) {
        const uint8_t *ie = lists[l];
        for (int i = 0; i < ie[1]; i++) {
            if (!(ie[2 + i] & 0x80))
                continue;
            int rate = ie[2 + i] & 0x7f;
            for (int k = 0; k < 4; k++)
                if (cck_rates[k] == rate)
                    cck |= 1u << k;
            for (int k = 0; k < 8; k++)
                if (ofdm_rates[k] == rate)
                    ofdm |= 1u << k;
        }
    }
    int lowest_cck = 4;
    for (int k = 3; k >= 0; k--)
        if (cck & (1u << k))
            lowest_cck = k;
    for (int k = 1; k < 4; k++)
        if (k < lowest_cck)
            cck |= 1u << k;
    cck |= 1;
    int lowest_ofdm = 8;
    for (int k = 7; k >= 0; k--)
        if (ofdm & (1u << k))
            lowest_ofdm = k;
    if (4 < lowest_ofdm)
        ofdm |= 1u << 4;
    if (2 < lowest_ofdm)
        ofdm |= 1u << 2;
    ofdm |= 1;
    *cck_bits = cck;
    *ofdm_bits = ofdm;
}

static int send_mac_context(bool with_bssid, bool associated)
{
    if (mld_mode)
        return mld_mac_context(with_bssid, associated);
    uint8_t context[148];
    memset(context, 0, sizeof(context));
    put32(context + 4, 2);
    put32(context + 8, 5);
    memcpy(context + 0x10, mac_address, 6);
    if (with_bssid)
        memcpy(context + 0x18, joined.bssid, 6);
    else
        memset(context + 0x18, 0xff, 6);
    uint32_t cck = 0x0f, ofdm = 0x15;
    if (with_bssid)
        ack_rates(&cck, &ofdm);
    put32(context + 0x20, cck);
    put32(context + 0x24, ofdm);
    if (with_bssid) {
        uint32_t protection = joined.protection ? 8 : 0;
        if (joined.ht && (joined.ht_protection == 1 || joined.ht_protection == 3))
            protection |= (1u << 23) | (1u << 24);
        put32(context + 0x28, protection);
        put32(context + 0x38, (joined.wmm ? 1u : 0) | (joined.ht ? 2u : 0));
        put32(context + 0x2c, !high_band() && (joined.capability & 0x20) ? 0x20 : 0);
        put32(context + 0x30, high_band() || (joined.capability & 0x400) ? 0x10 : 0);
    }
    put32(context + 0x34, associated ? 0x04 : 0x44);
    for (int ac = 0; ac < 4; ac++) {
        uint8_t *entry = context + 0x3c + ac * 8;
        put16(entry, 15);
        put16(entry + 2, 1023);
        entry[4] = 2;
        entry[5] = (uint8_t)(1u << ac);
    }
    if (with_bssid && joined.wmm) {
        static const int ucode_ac[4] = { 1, 0, 2, 3 };
        for (int i = 0; i < 4; i++) {
            const uint8_t *record = joined.wmm_ac[i];
            int aci = (record[0] >> 5) & 3;
            uint8_t *entry = context + 0x3c + ucode_ac[aci] * 8;
            put16(entry, (uint16_t)((1u << (record[1] & 15)) - 1));
            put16(entry + 2, (uint16_t)((1u << (record[1] >> 4)) - 1));
            entry[4] = record[0] & 15;
            entry[5] = (uint8_t)(1u << ucode_ac[aci]);
            put16(entry + 6, (uint16_t)(ie_le16(record + 2) * 32));
        }
    }
    uint32_t interval = with_bssid ? joined.interval : 0;
    uint32_t period = joined.dtim_period ? joined.dtim_period : 1;
    put32(context + 0x74, interval);
    put32(context + 0x7c, interval * period);
    put32(context + 0x84, 10);
    if (associated) {
        uint64_t offset = (uint64_t)joined.dtim_count * interval * 1024u;
        put32(context + 0x64, 1);
        put32(context + 0x68, joined.device_time + (uint32_t)offset);
        uint64_t dtim_tsf = joined.tsf + offset;
        memcpy(context + 0x6c, &dtim_tsf, 8);
        put32(context + 0x88, assoc_id);
        put32(context + 0x8c, joined.device_time);
    }
    return send_command(0, 0x28, context, sizeof(context), 0, 0, 500);
}

static int send_station(bool modify, uint8_t modify_mask, uint32_t queues, uint16_t aid)
{
    if (mld_mode) {
        (void)modify_mask;
        (void)queues;
        return mld_station(modify, aid);
    }
    uint8_t station[48];
    memset(station, 0, sizeof(station));
    station[0] = modify ? 1 : 0;
    put16(station + 2, 0xffff);
    put32(station + 4, 0);
    memcpy(station + 8, joined.bssid, 6);
    station[0x10] = 0;
    station[0x11] = modify_mask;
    uint32_t flags_mask = 0x3c020000;
    if (aid && joined.ht) {
        flags_mask |= (0xfu << 19) | (7u << 23);
        uint32_t flags = (uint32_t)(joined.ampdu & 3) << 19 | (uint32_t)((joined.ampdu >> 2) & 7) << 23;
        if (joined.streams >= 2 && two_streams())
            flags |= 1u << 28;
        put32(station + 0x14, flags);
        if (joined.wmm && chip->family != FAMILY_7000)
            station[0x2e] = 128;
    }
    put32(station + 0x18, flags_mask);
    station[0x23] = 0;
    put16(station + 0x24, aid);
    put32(station + 0x28, queues);
    uint8_t reply[8];
    memset(reply, 0, sizeof(reply));
    size_t station_size = chip->family == FAMILY_7000 ? 0x2c : sizeof(station);
    int length = send_command(0, 0x18, station, station_size, reply, sizeof(reply), 500);
    if (length < 4)
        return -1;
    return (reply[0] == 1) ? 0 : -1;
}

static void reset_tx_queue(int queue)
{
    int slot = queue - DATA_QUEUE;
    struct dma *ring = queue == DATA_QUEUE ? &data_ring : &mgmt_ring;
    memset(ring->virt, 0, LEGACY_TFD_RING);
    tx_write_index[slot] = 0;
    tx_read_index[slot] = 0;
    tx_last_status[slot] = 0;
    uint16_t *table = (uint16_t *)((uint8_t *)bc_tables.virt + 640 * queue);
    memset(table, 0, 640);
}

static bool enable_queue(int queue, uint8_t tid, uint8_t fifo)
{
    if (mld_mode) {
        (void)tid;
        (void)fifo;
        return queue == DATA_QUEUE ? mld_queues() : true;
    }
    reset_tx_queue(queue);
    write_direct(0x460, (uint32_t)queue << 8);
    uint8_t config[12] = { 0, 0, tid, (uint8_t)queue, 1, 0, fifo, 64, 0, 0, 0, 0 };
    return send_command(0, 0x1d, config, sizeof(config), 0, 0, 500) >= 0;
}

static void send_rate_table(void)
{
    if (mld_mode) {
        mld_rate_table();
        return;
    }
    static const int low_band[16] = { 108, 96, 72, 48, 36, 24, 22, 22, 11, 11, 4, 4, 2, 2, 2, 2 };
    static const int upper_band[16] = { 108, 96, 72, 48, 36, 24, 18, 18, 12, 12, 12, 12, 12, 12, 12, 12 };
    uint8_t table[88];
    memset(table, 0, sizeof(table));
    table[6] = 1;
    table[7] = (uint8_t)tx_mask();
    put16(table + 0x0c, 4000);
    table[0x0e] = 3;
    table[0x0f] = 63;
    for (int i = 0; i < 16; i++)
        put32(table + 0x14 + 4 * i, rate_flags(high_band() ? upper_band[i] : low_band[i]));
    if (joined.ht && assoc_id) {
        uint32_t sgi = (joined.ht_info & 0x20) ? 0x2000u : 0;
        int at = 0;
        if (joined.streams >= 2 && two_streams()) {
            static const int mimo[4] = { 15, 14, 13, 12 };
            for (int i = 0; i < 4; i++)
                put32(table + 0x14 + 4 * at++, 0x100u | 0xc000u | sgi | (uint32_t)mimo[i]);
        }
        for (int mcs = 7; mcs >= 0 && at < 13; mcs--)
            put32(table + 0x14 + 4 * at++, 0x100u | 0x4000u | sgi | (uint32_t)mcs);
        while (at < 16)
            put32(table + 0x14 + 4 * at++, rate_flags(high_band() ? 12 : 2));
        table[5] = joined.streams >= 2 && two_streams() ? 4 : 0;
    }
    send_command(0, 0x4e, table, sizeof(table), 0, 0, 500);
}

static int tx_frame_header(int queue, const uint8_t *header, size_t header_length, const uint8_t *body,
                           size_t body_length, uint32_t flags, uint32_t rate, uint8_t tid, uint16_t pm_timeout,
                           bool encrypt)
{
    if (mld_mode) {
        (void)flags;
        (void)rate;
        (void)tid;
        (void)pm_timeout;
        return mld_tx(queue == DATA_QUEUE ? 0 : 1, header, header_length, body, body_length, encrypt);
    }
    int slot_queue = queue - DATA_QUEUE;
    int index = tx_write_index[slot_queue];
    if (((index - tx_read_index[slot_queue]) & 0xff) >= TX_SLOTS - 4)
        return -1;
    if (body_length + 8 > TX_SLOT_BYTES - 256)
        return -1;
    struct dma *slots = queue == DATA_QUEUE ? &data_slots : &mgmt_slots;
    struct dma *ring = queue == DATA_QUEUE ? &data_ring : &mgmt_ring;
    uint8_t *buffer = (uint8_t *)slots->virt + (size_t)(index & (TX_SLOTS - 1)) * TX_SLOT_BYTES;
    uint64_t phys = slots->phys + (uint64_t)(index & (TX_SLOTS - 1)) * TX_SLOT_BYTES;
    memset(buffer, 0, 256);
    buffer[0] = 0x1c;
    put16(buffer + 2, (uint16_t)(queue << 8 | index));
    uint8_t *command = buffer + 4;
    size_t crypto = encrypt ? 8 : 0;
    uint16_t length = (uint16_t)(header_length + crypto + body_length);
    put16(command, length);
    uint16_t assist = (uint16_t)(((header_length + crypto) / 2) << 8);
    if (header_length & 3)
        assist |= 0x2000;
    put16(command + 2, assist);
    if (header_length & 3)
        flags |= 0x100000;
    put32(command + 4, flags);
    put32(command + 0x0c, rate);
    command[0x10] = 0;
    if (encrypt) {
        command[0x11] = 0x02;
        memcpy(command + 0x14, session.ptk + 32, 16);
    }
    put32(command + 0x28, 0xffffffff);
    put32(command + 0x2c, (uint32_t)(phys + 12));
    command[0x30] = (uint8_t)(phys >> 32);
    command[0x31] = 60;
    command[0x32] = 15;
    command[0x33] = tid;
    put16(command + 0x34, pm_timeout);
    memcpy(command + 0x38, header, header_length);
    if (encrypt)
        command[0x38 + 1] |= 0x40;
    uint8_t *payload = buffer + 256;
    if (encrypt) {
        tx_pn++;
        payload[0] = (uint8_t)tx_pn;
        payload[1] = (uint8_t)(tx_pn >> 8);
        payload[2] = 0;
        payload[3] = 0x20;
        payload[4] = (uint8_t)(tx_pn >> 16);
        payload[5] = (uint8_t)(tx_pn >> 24);
        payload[6] = (uint8_t)(tx_pn >> 32);
        payload[7] = (uint8_t)(tx_pn >> 40);
    }
    memcpy(payload + crypto, body, body_length);
    uint8_t *tfd = (uint8_t *)ring->virt + index * 128;
    memset(tfd, 0, 128);
    set_tb(tfd, 0, phys, 20);
    set_tb(tfd, 1, phys + 20, (uint32_t)((4 + 56 + header_length - 20 + 3) & ~3u));
    set_tb(tfd, 2, phys + 256, (uint32_t)(crypto + body_length));
    uint16_t count = (uint16_t)(length + 8 + (encrypt ? 8 : 0));
    uint16_t *table = (uint16_t *)((uint8_t *)bc_tables.virt + 640 * queue);
    table[index] = count;
    if (index < 64)
        table[256 + index] = count;
    tx_write_index[slot_queue] = (index + 1) & 0xff;
    write32(0x460, (uint32_t)tx_write_index[slot_queue] | (uint32_t)queue << 8);
    return index;
}

static int tx_frame(int queue, const uint8_t *header, const uint8_t *body, size_t body_length, uint32_t flags,
                    uint32_t rate, uint8_t tid, uint16_t pm_timeout, bool encrypt)
{
    return tx_frame_header(queue, header, 24, body, body_length, flags, rate, tid, pm_timeout, encrypt);
}

static int send_management(const uint8_t *frame, size_t length, uint16_t pm_timeout)
{
    uint32_t flags = 0x8 | 0x2000 | (high_band() ? 0 : 0x1800);
    return tx_frame(MGMT_QUEUE, frame, frame + 24, length - 24, flags, rate_flags(lowest_basic_rate()), 8, pm_timeout,
                    false);
}

static int send_ethernet(const uint8_t *frame, size_t length, bool eapol)
{
    static uint8_t buffer[2400];
    if (length > 1600)
        return -1;
    bool qos = joined.wmm;
    size_t size = dot11_from_ethernet(buffer, frame, length, mac_address, joined.bssid, qos);
    if (!size)
        return -1;
    memcpy(buffer + 10, mac_address, 6);
    size_t header = qos ? 26 : 24;
    uint32_t flags = 0x8;
    if (qos) {
        put16(buffer + 22, (uint16_t)(qos_sequence << 4));
        qos_sequence = (qos_sequence + 1) & 0xfff;
    } else {
        flags |= 0x2000;
    }
    uint32_t rate = rate_flags(lowest_basic_rate());
    if (keys_installed && !eapol)
        flags |= 0x10;
    return tx_frame_header(DATA_QUEUE, buffer, header, buffer + header, size - header, flags, rate, 0,
                           eapol ? 2 : 0, keys_installed);
}

static void wifi_nic_send(const void *frame, size_t length)
{
    if (link_state != LINK_UP)
        return;
    send_ethernet(frame, length, false);
}

static size_t wifi_nic_receive(void *buffer, size_t size)
{
    if (rx_queue_tail == rx_queue_head)
        return 0;
    size_t length = rx_queue_length[rx_queue_tail];
    if (length > size)
        length = size;
    memcpy(buffer, rx_queue[rx_queue_tail], length);
    rx_queue_tail = (rx_queue_tail + 1) % RX_FRAMES;
    return length;
}

static struct nic wifi_nic = { "Wi-Fi", wifi_nic_send, wifi_nic_receive };

static int install_key(uint8_t offset, uint16_t flags, const uint8_t *key, const uint8_t *rsc)
{
    if (mld_mode) {
        (void)offset;
        (void)rsc;
        return mld_key(flags, key);
    }
    uint8_t command[64];
    memset(command, 0, sizeof(command));
    command[0] = 0;
    command[1] = offset;
    put16(command + 2, flags);
    if (key)
        memcpy(command + 4, key, 16);
    if (rsc) {
        command[0x24] = rsc[0];
        command[0x25] = rsc[1];
        command[0x28] = rsc[2];
        command[0x29] = rsc[3];
        command[0x2a] = rsc[4];
        command[0x2b] = rsc[5];
    }
    return send_command(0, 0x17, command, sizeof(command), 0, 0, 500);
}

static void install_group_key(void)
{
    if (session.gtk_length < 16 || session.gtk_index == gtk_installed_index)
        return;
    int old_offset = gtk_offset;
    int new_offset = gtk_offset == 1 ? 2 : 1;
    install_key((uint8_t)new_offset, (uint16_t)(0x400a | session.gtk_index << 8), session.gtk, gtk_rsc);
    if (gtk_installed_index >= 0)
        install_key((uint8_t)old_offset, (uint16_t)(0x4808 | gtk_installed_index << 8), 0, 0);
    gtk_offset = new_offset;
    gtk_installed_index = session.gtk_index;
    kprintf("wifi: group key %d installed\n", session.gtk_index);
}

static void send_time_quota(bool active)
{
    if (chip->family == FAMILY_9000)
        return;
    if (chip->family == FAMILY_7000) {
        uint8_t old[48];
        memset(old, 0, sizeof(old));
        for (int i = 0; i < 4; i++)
            put32(old + 12 * i, 0xffffffff);
        if (active) {
            put32(old, 0);
            put32(old + 4, 128);
        }
        send_command(0, 0x2c, old, sizeof(old), 0, 0, 500);
        return;
    }
    uint8_t quota[64];
    memset(quota, 0xff, sizeof(quota));
    for (int i = 0; i < 4; i++) {
        put32(quota + 16 * i + 4, 0);
        put32(quota + 16 * i + 8, 0);
        put32(quota + 16 * i + 12, 0);
    }
    if (active) {
        put32(quota, 0);
        put32(quota + 4, 128);
    }
    send_command(0, 0x2c, quota, sizeof(quota), 0, 0, 500);
}

static void protect_session(void)
{
    if (mld_mode) {
        mld_protect();
        return;
    }
    uint8_t event[36];
    memset(event, 0, sizeof(event));
    put32(event + 4, 1);
    put32(event + 0x10, 500);
    put32(event + 0x18, 1);
    put32(event + 0x1c, 600);
    event[0x20] = 1;
    put16(event + 0x22, 0x0803);
    te_started = false;
    te_uid = 0xffffffff;
    send_command(0, 0x29, event, sizeof(event), 0, 0, 500);
}

static void teardown_link(void)
{
    connected_data = false;
    joining = false;
    if (net_attached) {
        net_detach();
        net_attached = false;
    }
    if (station_added && mld_mode) {
        mld_teardown();
        station_added = false;
        phy_added = false;
    } else if (station_added) {
        send_time_quota(false);
        uint8_t disable[12] = { 0, 0, 0, DATA_QUEUE, 0, 0, 1, 64, 0, 0, 0, 0 };
        send_command(0, 0x1d, disable, sizeof(disable), 0, 0, 500);
        disable[2] = 8;
        disable[3] = MGMT_QUEUE;
        disable[6] = 3;
        send_command(0, 0x1d, disable, sizeof(disable), 0, 0, 500);
        uint8_t remove[4] = { 0, 0, 0, 0 };
        send_command(0, 0x19, remove, sizeof(remove), 0, 0, 500);
        station_added = false;
    }
    send_mac_context(false, false);
    keys_installed = false;
    gtk_installed_index = -1;
    link_state = LINK_IDLE;
}

static void link_failed(const char *fmt, const char *detail)
{
    char text[112];
    format(text, sizeof(text), fmt, detail);
    teardown_link();
    wifi_set_state(WIFI_READY, "%s", text);
}

static void start_auth(void)
{
    uint8_t frame[64];
    size_t length = dot11_auth(frame, mac_address, joined.bssid);
    auth_status = -1;
    send_management(frame, length, 2);
    link_state = LINK_AUTH;
    link_deadline = timer_ticks() + 400;
}

static void start_assoc(void)
{
    uint8_t frame[256];
    size_t length = dot11_assoc_request(frame, mac_address, joined.bssid, joined.ssid, joined.secure, high_band(),
                                        joined.capability);
    if (joined.rates[1]) {
        size_t at = 24 + 4 + 2 + strlen(joined.ssid);
        uint8_t tail[64];
        size_t rest = 0;
        size_t old_rates = high_band() ? 10 : 16;
        if (length > at + old_rates) {
            rest = length - at - old_rates;
            memcpy(tail, frame + at + old_rates, rest);
        }
        size_t rates_length = 2u + joined.rates[1];
        memcpy(frame + at, joined.rates, rates_length);
        at += rates_length;
        if (joined.extended[1]) {
            memcpy(frame + at, joined.extended, 2u + joined.extended[1]);
            at += 2u + joined.extended[1];
        }
        memcpy(frame + at, tail, rest);
        length = at + rest;
    }
    if (joined.wmm) {
        static const uint8_t wmm[9] = { 0xdd, 0x07, 0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00 };
        memcpy(frame + length, wmm, sizeof(wmm));
        length += sizeof(wmm);
    }
    if (joined.ht && joined.wmm) {
        uint8_t *ht = frame + length;
        memset(ht, 0, 28);
        ht[0] = 45;
        ht[1] = 26;
        put16(ht + 2, 0x012c);
        ht[4] = 0x17;
        ht[5] = 0xff;
        ht[6] = two_streams() ? 0xff : 0;
        length += 28;
    }
    assoc_status = -1;
    send_management(frame, length, 3);
    link_state = LINK_ASSOC;
    link_deadline = timer_ticks() + 500;
}

static void finish_association(void)
{
    if (mld_mode) {
        mld_finish_association();
        return;
    }
    send_mac_context(true, true);
    send_station(true, 0, 0x30, assoc_id);
    send_rate_table();
    send_time_quota(true);
    uint8_t power[40];
    memset(power, 0, sizeof(power));
    put16(power + 4, 1);
    uint32_t period = joined.dtim_period ? joined.dtim_period : 1;
    uint32_t keep_alive = (3u * period * joined.interval * 1024u + 999999u) / 1000000u;
    put16(power + 6, (uint16_t)(keep_alive < 25 ? 25 : keep_alive));
    send_command(0, 0xa9, power, sizeof(power), 0, 0, 500);
    kprintf("wifi: associated with %s, id %d\n", joined.ssid, assoc_id);
}

static void link_up(void)
{
    link_state = LINK_UP;
    connected_data = true;
    rx_queue_head = rx_queue_tail = 0;
    address_shown = false;
    wifi_set_state(WIFI_CONNECTED, "Connected to %s. Getting an address...", joined.ssid);
    net_attached = net_attach(&wifi_nic, mac_address);
}

static void process_eapol(void)
{
    if (!eapol_length)
        return;
    uint8_t frame[512];
    size_t length = eapol_length;
    memcpy(frame, eapol_buffer, length);
    eapol_length = 0;
    if (!joined.secure || length < 4 + 69)
        return;
    memcpy(gtk_rsc, frame + 4 + 61, 8);
    uint8_t reply[300];
    int reply_length = wpa_handle_eapol(&session, frame, length, reply + 14, sizeof(reply) - 14);
    if (reply_length <= 0)
        return;
    memcpy(reply, joined.bssid, 6);
    memcpy(reply + 6, mac_address, 6);
    reply[12] = 0x88;
    reply[13] = 0x8e;
    int index = send_ethernet(reply, 14u + (size_t)reply_length, true);
    if (link_state == LINK_HANDSHAKE && session.done) {
        key_msg4_index = index;
        link_state = LINK_KEYS;
        link_deadline = timer_ticks() + 300;
    } else if (link_state == LINK_UP) {
        install_group_key();
    }
}

static void answer_addba(void)
{
    if (!addba_pending)
        return;
    uint8_t frame[24 + 9];
    memset(frame, 0, 24);
    frame[0] = 0xd0;
    memcpy(frame + 4, joined.bssid, 6);
    memcpy(frame + 10, mac_address, 6);
    memcpy(frame + 16, joined.bssid, 6);
    frame[24] = 3;
    frame[25] = 1;
    frame[26] = addba_request[2];
    put16(frame + 27, 37);
    memcpy(frame + 29, addba_request + 3, 4);
    addba_pending = false;
    send_management(frame, sizeof(frame), 0);
}

static void advance_link(void)
{
    uint64_t now = timer_ticks();
    if (link_state >= LINK_HANDSHAKE)
        answer_addba();
    if (kicked_reason >= 0 && link_state != LINK_IDLE) {
        int reason = kicked_reason;
        kicked_reason = -1;
        bool was_up = link_state == LINK_UP;
        char detail[16];
        format(detail, sizeof(detail), "%d", reason);
        link_failed(was_up ? "Disconnected by the network (reason %s)" : "The network turned flint away (reason %s)",
                    detail);
        return;
    }
    switch (link_state) {
    case LINK_IDLE:
        return;
    case LINK_WAIT_SLOT:
        if (te_started || now >= link_deadline) {
            if (!te_started)
                kprintf("wifi: no time slot notice, sending anyway\n");
            link_tries = 0;
            start_auth();
        }
        return;
    case LINK_AUTH:
        if (auth_status == 0) {
            kprintf("wifi: authenticated\n");
            link_tries = 0;
            start_assoc();
        } else if (auth_status > 0) {
            char detail[16];
            format(detail, sizeof(detail), "%d", auth_status);
            link_failed("The network refused flint (code %s)", detail);
        } else if (now >= link_deadline) {
            if (++link_tries >= 4) {
                char detail[48];
                format(detail, sizeof(detail), "last send status %x", tx_last_status[1]);
                link_failed("The network did not answer (%s)", detail);
            } else {
                start_auth();
            }
        }
        return;
    case LINK_ASSOC:
        if (assoc_status == 0) {
            finish_association();
            if (joined.secure) {
                link_state = LINK_HANDSHAKE;
                link_deadline = now + 6000;
                wifi_set_state(WIFI_CONNECTING, "Joined %s, checking the password...", joined.ssid);
            } else {
                link_up();
            }
        } else if (assoc_status > 0) {
            char detail[16];
            format(detail, sizeof(detail), "%d", assoc_status);
            link_failed("The network would not let flint join (code %s)", detail);
        } else if (now >= link_deadline) {
            if (++link_tries >= 4)
                link_failed("The network did not answer the join request%s", "");
            else
                start_assoc();
        }
        return;
    case LINK_HANDSHAKE:
        process_eapol();
        if (link_state == LINK_HANDSHAKE && now >= link_deadline)
            link_failed("The password seems to be wrong%s", "");
        return;
    case LINK_KEYS:
        if (((tx_read_index[0] - key_msg4_index - 1) & 0x80) == 0 || now >= link_deadline) {
            install_key(0, 0x000a, session.ptk + 32, 0);
            tx_pn = 0;
            keys_installed = true;
            install_group_key();
            kprintf("wifi: keys installed\n");
            link_up();
        }
        return;
    case LINK_UP:
        process_eapol();
        if (!address_shown && net_attached && net_local_ip()) {
            address_shown = true;
            wifi_set_state(WIFI_CONNECTED, "Connected to %s", joined.ssid);
        }
        return;
    }
}

int iwl8000_connect(const char *ssid, const char *password)
{
    if (!running_8000 || (link_state != LINK_IDLE && link_state != LINK_UP))
        return -1;
    const struct bss *best = 0;
    for (int i = 0; i < BSS_MAX; i++)
        if (bss_list[i].used && !strcmp(bss_list[i].ssid, ssid) && (!best || bss_list[i].signal > best->signal))
            best = &bss_list[i];
    if (!best) {
        wifi_set_state(WIFI_READY, "%s is not in range anymore. Scan again.", ssid);
        return -1;
    }
    if (best->secure && !best->psk) {
        wifi_set_state(WIFI_READY, "%s uses a kind of security flint cannot join yet", ssid);
        return -1;
    }
    size_t password_length = strlen(password);
    if (best->secure && (password_length < 8 || password_length > 63)) {
        wifi_set_state(WIFI_READY, "Wi-Fi passwords are 8 to 63 characters");
        return -1;
    }
    iwl_busy = true;
    if (link_state == LINK_UP || station_added)
        teardown_link();
    joined = *best;
    str_copy(link_password, password, sizeof(link_password));
    wifi_set_state(WIFI_CONNECTING, "Connecting to %s on channel %d...", joined.ssid, joined.channel);
    if (mld_mode) {
        if (!mld_phy_link()) {
            iwl_busy = false;
            wifi_set_state(WIFI_READY, "Could not tune the radio %s", last_error);
            return -1;
        }
        phy_added = true;
    } else {
        uint8_t phy[40];
        memset(phy, 0, sizeof(phy));
        put32(phy + 4, phy_added ? 2 : 1);
        uint32_t rxchain = rx_mask() << 1 | 1u << 10 | 1u << 12;
        size_t phy_size = 36;
        if (chip->family == FAMILY_9000) {
            put32(phy + 0x10, (uint32_t)joined.channel);
            phy[0x14] = high_band() ? 0 : 1;
            put32(phy + 0x18, tx_mask());
            put32(phy + 0x1c, rxchain);
            phy_size = 40;
        } else {
            phy[0x10] = high_band() ? 0 : 1;
            phy[0x11] = (uint8_t)joined.channel;
            put32(phy + 0x14, tx_mask());
            put32(phy + 0x18, rxchain);
        }
        last_error[0] = 0;
        if (send_command(0, 0x08, phy, phy_size, 0, 0, 500) < 0) {
            iwl_busy = false;
            wifi_set_state(WIFI_READY, "Could not tune the radio %s", last_error);
            return -1;
        }
        if (!phy_added) {
            uint8_t binding[24];
            memset(binding, 0, sizeof(binding));
            put32(binding + 4, 1);
            put32(binding + 0x0c, 0xffffffff);
            put32(binding + 0x10, 0xffffffff);
            uint8_t reply[4] = { 1, 0, 0, 0 };
            if (send_command(0, 0x2b, binding, sizeof(binding), reply, sizeof(reply), 500) < 0 || le32(reply) != 0) {
                iwl_busy = false;
                wifi_set_state(WIFI_READY, "Could not bind the radio (%x) %s", le32(reply), last_error);
                return -1;
            }
            phy_added = true;
        }
    }
    joining = true;
    assoc_id = 0;
    qos_sequence = 0;
    addba_pending = false;
    auth_status = -1;
    assoc_status = -1;
    kicked_reason = -1;
    eapol_length = 0;
    send_mac_context(true, false);
    if (send_station(false, 0, 0, 0) < 0) {
        joining = false;
        iwl_busy = false;
        wifi_set_state(WIFI_READY, "Could not add the network as a station %s", last_error);
        return -1;
    }
    station_added = true;
    send_rate_table();
    if (!enable_queue(MGMT_QUEUE, 8, 3) || send_station(true, 0x80, 1u << MGMT_QUEUE, 0) < 0 ||
        !enable_queue(DATA_QUEUE, 0, 1) || send_station(true, 0x80, 1u << MGMT_QUEUE | 1u << DATA_QUEUE, 0) < 0) {
        link_failed("Could not set up the send queues %s", last_error);
        iwl_busy = false;
        return -1;
    }
    if (joined.secure) {
        uint8_t snonce[32];
        random_fill(snonce, sizeof(snonce));
        wpa_session_start(&session, link_password, (const uint8_t *)joined.ssid, strlen(joined.ssid), mac_address,
                          joined.bssid, snonce);
    }
    protect_session();
    link_state = LINK_WAIT_SLOT;
    link_deadline = timer_ticks() + 300;
    iwl_busy = false;
    return 0;
}

void iwl8000_disconnect(void)
{
    if (!running_8000)
        return;
    iwl_busy = true;
    if (link_state != LINK_IDLE || station_added) {
        uint8_t frame[26];
        if (link_state == LINK_UP) {
            memset(frame, 0, sizeof(frame));
            frame[0] = 0xc0;
            memcpy(frame + 4, joined.bssid, 6);
            memcpy(frame + 10, mac_address, 6);
            memcpy(frame + 16, joined.bssid, 6);
            frame[24] = 3;
            send_management(frame, sizeof(frame), 2);
            for (int i = 0; i < 50; i++) {
                rx_poll();
                delay_us(1000);
            }
        }
        teardown_link();
    }
    iwl_busy = false;
    wifi_set_state(WIFI_READY, "Disconnected. Press Scan to look for networks.");
}

void iwl8000_poll(void)
{
    if (!running_8000 || iwl_busy)
        return;
    iwl_busy = true;
    if (read32(CSR_INT) & INT_SW_ERR) {
        report_crash();
        running_8000 = false;
        connected_data = false;
        link_state = LINK_IDLE;
        if (net_attached) {
            net_detach();
            net_attached = false;
        }
        wifi_set_state(WIFI_FAILED, "%s", last_error);
        iwl_busy = false;
        return;
    }
    bool was_scanning = !scan_done;
    rx_poll();
    if (was_scanning && scan_done)
        wifi_scan_finished();
    advance_link();
    iwl_busy = false;
}

#define MLD_RING 256

static struct dma mld_cmdq;
static int mld_cmdq_size;
static uint32_t mld_cmd_ptr;
static struct dma g2_free;
static struct dma g2_used;
static struct dma g2_context;
static int mld_rx_read;
static int mld_rx_write;
static struct dma mld_ring[2];
static struct dma mld_bc[2];
static int mld_qid[2] = { -1, -1 };
static uint32_t mld_tx_ptr[2];
static uint32_t rf_id;
static volatile bool pnvm_done;
static struct dma pnvm_array;
static struct dma pnvm_blocks[8];
static const char *mld_firmware;

static uint32_t mld_wrap(void)
{
    return mld_gen3 ? 0xffff : 0xff;
}

static void tfh_tb(uint8_t *tfd, int index, uint64_t address, uint32_t length)
{
    uint8_t *tb = tfd + 2 + 10 * index;
    put16(tb, (uint16_t)length);
    put32(tb + 2, (uint32_t)address);
    put32(tb + 6, (uint32_t)(address >> 32));
    put16(tfd, (uint16_t)(index + 1));
}

static int mld_send_command(uint8_t group, uint8_t command, const void *payload, size_t length, void *response,
                            size_t max, int timeout_ms)
{
    size_t total = 8 + length;
    uint8_t version = cmd_version;
    cmd_version = 0;
    if (total > CMD_SLOT_BYTES)
        return -1;
    uint32_t ptr = mld_cmd_ptr;
    int slot = (int)(ptr & (uint32_t)(mld_cmdq_size - 1));
    int buffer_slot = (int)(ptr & (CMD_SLOTS - 1));
    uint8_t *buffer = (uint8_t *)cmd_buffers.virt + buffer_slot * CMD_SLOT_BYTES;
    uint64_t phys = cmd_buffers.phys + (uint64_t)buffer_slot * CMD_SLOT_BYTES;
    memset(buffer, 0, 8);
    buffer[0] = command;
    buffer[1] = group;
    put16(buffer + 2, (uint16_t)(ptr & 0xff));
    put16(buffer + 4, (uint16_t)length);
    buffer[7] = version;
    if (length)
        memcpy(buffer + 8, payload, length);
    uint8_t *tfd = (uint8_t *)mld_cmdq.virt + slot * 256;
    memset(tfd, 0, 256);
    tfh_tb(tfd, 0, phys, total < 20 ? (uint32_t)total : 20);
    if (total > 20)
        tfh_tb(tfd, 1, phys + 20, (uint32_t)(total - 20));
    response_buffer = response;
    response_max = max;
    response_length = 0;
    response_ready = false;
    wait_index = (int)(ptr & 0xff);
    last_group = group;
    last_command = command;
    mld_cmd_ptr = (ptr + 1) & mld_wrap();
    write32(0x460, mld_cmd_ptr);
    for (int waited = 0; waited < timeout_ms * 10; waited++) {
        rx_poll();
        if (response_ready)
            break;
        if (read32(CSR_INT) & INT_SW_ERR) {
            report_crash();
            break;
        }
        delay_us(100);
    }
    wait_index = -1;
    return response_ready ? (int)response_length : -1;
}

static void mld_restock(int rbid)
{
    if (mld_gen3) {
        struct rx_free_desc *ring = rx_free_ring.virt;
        ring[mld_rx_write].rbid = (uint16_t)rbid;
        ring[mld_rx_write].address = rx_buffers[rbid - 1].phys;
    } else {
        uint64_t *ring = g2_free.virt;
        ring[mld_rx_write] = (rx_buffers[rbid - 1].phys & ~0xfffull) | (uint64_t)rbid;
    }
    mld_rx_write = (mld_rx_write + 1) & (RX_BUFFERS - 1);
}

static void mld_rx_poll(void)
{
    volatile uint16_t *closed = rx_status.virt;
    int count = (closed[0] & 0xfff) & (RX_BUFFERS - 1);
    bool moved = false;
    while (mld_rx_read != count) {
        int rbid;
        bool fragment = false;
        if (mld_gen3) {
            const uint8_t *used = (const uint8_t *)rx_used_ring.virt + 32 * mld_rx_read;
            rbid = le16(used + 4);
            fragment = used[6] & 1;
        } else {
            rbid = (int)(((uint32_t *)g2_used.virt)[mld_rx_read] & 0xfff);
        }
        mld_rx_read = (mld_rx_read + 1) & (RX_BUFFERS - 1);
        moved = true;
        if (rbid < 1 || rbid > RX_BUFFERS)
            continue;
        const uint8_t *rb = rx_buffers[rbid - 1].virt;
        size_t offset = 0;
        while (!fragment && offset + 8 < PAGE_SIZE) {
            uint32_t flags = le32(rb + offset);
            if (flags == 0x55550000)
                break;
            size_t size = flags & 0x3fff;
            if (size < 4 || offset + 4 + size > PAGE_SIZE)
                break;
            handle_packet(rb + offset, size - 4);
            if (mld_gen3)
                break;
            offset += (size + 4 + 63) & ~(size_t)63;
        }
        mld_restock(rbid);
    }
    if (moved)
        write32(RFH_Q0_FRBDCB_WIDX_TRG, (uint32_t)mld_rx_write & ~7u);
}

static void mld_group_packet(uint8_t group, uint8_t command, const uint8_t *payload, size_t length)
{
    if (group == 0x0c && command == 0xfe)
        pnvm_done = true;
    else if (group == 3 && command == 0xfb && length >= 12 && le32(payload + 4) == 1 && le32(payload + 8) == 1)
        te_started = true;
}

static void mld_tx_response(const uint8_t *payload, size_t length)
{
    int count = payload[0] ? payload[0] : 1;
    if (length < 0x2c + 4u * (size_t)count)
        return;
    int queue = le16(payload + 0x24);
    int slot = queue == mld_qid[0] ? 0 : queue == mld_qid[1] ? 1 : -1;
    if (slot < 0)
        return;
    tx_last_status[slot] = le16(payload + 0x28) & 0xff;
    tx_read_index[slot] = (int)(le32(payload + 0x28 + 4 * count) & 0xff);
}

static uint32_t mld_rate(void)
{
    static const int cck[4] = { 2, 4, 11, 22 };
    static const int ofdm[8] = { 12, 18, 24, 36, 48, 72, 96, 108 };
    int rate = lowest_basic_rate();
    uint32_t antenna = high_band() ? 0x4000 : 0x8000;
    for (int i = 0; i < 4; i++)
        if (cck[i] == rate && !high_band())
            return antenna | (uint32_t)i;
    for (int i = 0; i < 8; i++)
        if (ofdm[i] == rate)
            return antenna | 0x100 | (uint32_t)i;
    return antenna | (high_band() ? 0x100u : 0u);
}

static int mld_tx(int slot, const uint8_t *header, size_t header_length, const uint8_t *body, size_t body_length,
                  bool encrypt)
{
    if (mld_qid[slot] < 0)
        return -1;
    uint32_t ptr = mld_tx_ptr[slot];
    int index = (int)(ptr & (MLD_RING - 1));
    if (((index - tx_read_index[slot]) & 0xff) >= TX_SLOTS - 4 || body_length > TX_SLOT_BYTES - 256)
        return -1;
    struct dma *slots = slot == 0 ? &data_slots : &mgmt_slots;
    uint8_t *buffer = (uint8_t *)slots->virt + (size_t)(index & (TX_SLOTS - 1)) * TX_SLOT_BYTES;
    uint64_t phys = slots->phys + (uint64_t)(index & (TX_SLOTS - 1)) * TX_SLOT_BYTES;
    memset(buffer, 0, 256);
    buffer[0] = 0x1c;
    put16(buffer + 2, (uint16_t)((mld_qid[slot] & 0x1f) << 8 | (index & 0xff)));
    uint8_t *command = buffer + 4;
    size_t command_length = mld_gen3 ? 0x1c : 0x14;
    uint16_t length = (uint16_t)(header_length + body_length);
    uint32_t assist = (uint32_t)(header_length / 2) << 8 | ((header_length & 3) ? 0x2000u : 0);
    uint32_t flags = encrypt ? 0 : 0x3;
    put16(command, length);
    if (mld_gen3) {
        put16(command + 2, (uint16_t)flags);
        put32(command + 4, assist);
    } else {
        put16(command + 2, (uint16_t)assist);
        put32(command + 4, flags);
    }
    put32(command + 0x10, mld_rate());
    memcpy(command + command_length, header, header_length);
    if (encrypt)
        command[command_length + 1] |= 0x40;
    memcpy(buffer + 256, body, body_length);
    uint8_t *tfd = (uint8_t *)mld_ring[slot].virt + index * 256;
    memset(tfd, 0, 256);
    tfh_tb(tfd, 0, phys, 20);
    tfh_tb(tfd, 1, phys + 20, (uint32_t)((4 + command_length + header_length - 20 + 3) & ~3u));
    tfh_tb(tfd, 2, phys + 256, (uint32_t)body_length);
    uint16_t *table = mld_bc[slot].virt;
    table[index] = mld_gen3 ? length : (uint16_t)((length + 3) / 4);
    mld_tx_ptr[slot] = (ptr + 1) & mld_wrap();
    write32(0x460, mld_tx_ptr[slot] | (uint32_t)mld_qid[slot] << 16);
    return index;
}

static int mld_mac_config(uint32_t action, bool associated, uint16_t aid, uint32_t filter)
{
    uint8_t c[0x34];
    memset(c, 0, sizeof(c));
    put32(c + 0x04, action);
    put32(c + 0x08, 5);
    memcpy(c + 0x0c, mac_address, 6);
    put32(c + 0x14, filter);
    c[0x24] = associated ? 1 : 0;
    put16(c + 0x28, aid);
    return send_command(3, 0x08, c, sizeof(c), 0, 0, 500);
}

static int mld_link_config(uint32_t action, uint32_t mask, bool active, uint32_t phy_id, bool full)
{
    uint8_t c[0xd0];
    memset(c, 0, sizeof(c));
    put32(c + 0x00, action);
    put32(c + 0x0c, phy_id);
    memcpy(c + 0x10, mac_address, 6);
    put32(c + 0x18, mask);
    put32(c + 0x1c, active ? 1 : 0);
    uint32_t cck = 0x0f, ofdm = 0x15;
    if (full)
        ack_rates(&cck, &ofdm);
    put32(c + 0x24, cck);
    put32(c + 0x28, ofdm);
    static const uint8_t fifo[4] = { 0x02, 0x04, 0x08, 0x10 };
    for (int ac = 0; ac < 4; ac++) {
        uint8_t *entry = c + 0x3c + ac * 8;
        put16(entry, 15);
        put16(entry + 2, 1023);
        entry[4] = 2;
        entry[5] = fifo[ac];
    }
    if (full) {
        put32(c + 0x2c, !high_band() && (joined.capability & 0x20) ? 1 : 0);
        put32(c + 0x30, high_band() || (joined.capability & 0x400) ? 1 : 0);
        uint32_t protection = joined.protection ? 1 : 0;
        if (joined.ht && (joined.ht_protection == 1 || joined.ht_protection == 3))
            protection |= 6;
        put32(c + 0x34, protection);
        put32(c + 0x38, (joined.wmm ? 1u : 0) | (joined.ht ? 2u : 0));
        if (joined.wmm) {
            static const int ucode_ac[4] = { 1, 0, 2, 3 };
            for (int i = 0; i < 4; i++) {
                const uint8_t *record = joined.wmm_ac[i];
                int aci = (record[0] >> 5) & 3;
                uint8_t *entry = c + 0x3c + ucode_ac[aci] * 8;
                put16(entry, (uint16_t)((1u << (record[1] & 15)) - 1));
                put16(entry + 2, (uint16_t)((1u << (record[1] >> 4)) - 1));
                entry[4] = record[0] & 15;
                entry[5] = fifo[ucode_ac[aci]];
                put16(entry + 6, (uint16_t)(ie_le16(record + 2) * 32));
            }
        }
        uint32_t period = joined.dtim_period ? joined.dtim_period : 1;
        put32(c + 0x88, joined.interval);
        put32(c + 0x8c, (uint32_t)joined.interval * period);
    }
    return send_command(3, 0x09, c, sizeof(c), 0, 0, 500);
}

static bool mld_phy_link(void)
{
    uint8_t phy[0x20];
    memset(phy, 0, sizeof(phy));
    put32(phy + 0x04, phy_added ? 2 : 1);
    put32(phy + 0x08, (uint32_t)joined.channel);
    phy[0x0c] = high_band() ? 0 : 1;
    if (send_command(0, 0x08, phy, sizeof(phy), 0, 0, 500) < 0)
        return false;
    uint8_t rlc[0x20];
    memset(rlc, 0, sizeof(rlc));
    put32(rlc + 0x04, 0x2806);
    cmd_version = 2;
    send_command(5, 0x08, rlc, sizeof(rlc), 0, 0, 500);
    return mld_link_config(2, 0x00, false, 0, false) >= 0 && mld_link_config(2, 0x03, true, 0, true) >= 0;
}

static int mld_mac_context(bool with_bssid, bool associated)
{
    (void)with_bssid;
    return mld_mac_config(2, associated, associated ? assoc_id : 0, associated ? 0x04 : 0x0c);
}

static int mld_station(bool modify, uint16_t aid)
{
    (void)modify;
    uint8_t c[0x60];
    memset(c, 0, sizeof(c));
    memcpy(c + 0x08, joined.bssid, 6);
    memcpy(c + 0x10, joined.bssid, 6);
    put32(c + 0x1c, aid);
    if (aid && joined.ht) {
        put32(c + 0x28, joined.streams >= 2 ? 1 : 0);
        put32(c + 0x38, (joined.ampdu >> 2) & 7);
        put32(c + 0x3c, joined.ampdu & 3);
    }
    if (joined.wmm)
        put32(c + 0x40, 128);
    return send_command(3, 0x0a, c, sizeof(c), 0, 0, 500) >= 0 ? 0 : -1;
}

static bool mld_queues(void)
{
    static const uint8_t tids[2] = { 0, 15 };
    for (int slot = 0; slot < 2; slot++) {
        if (!alloc_once(&mld_ring[slot], MLD_RING * 256) || !alloc_once(&mld_bc[slot], 0x800))
            return false;
        memset(mld_ring[slot].virt, 0, MLD_RING * 256);
        memset(mld_bc[slot].virt, 0, 0x800);
        uint8_t c[0x24];
        memset(c, 0, sizeof(c));
        put32(c + 0x04, 1);
        c[0x08] = tids[slot];
        put32(c + 0x10, 5);
        put32(c + 0x14, (uint32_t)mld_bc[slot].phys);
        put32(c + 0x18, (uint32_t)(mld_bc[slot].phys >> 32));
        put32(c + 0x1c, (uint32_t)mld_ring[slot].phys);
        put32(c + 0x20, (uint32_t)(mld_ring[slot].phys >> 32));
        uint8_t reply[8];
        memset(reply, 0, sizeof(reply));
        if (send_command(5, 0x17, c, sizeof(c), reply, sizeof(reply), 500) < 4)
            return false;
        mld_qid[slot] = le16(reply);
        mld_tx_ptr[slot] = le32(reply + 4) & mld_wrap();
        tx_read_index[slot] = (int)(mld_tx_ptr[slot] & 0xff);
        tx_last_status[slot] = 0;
    }
    kprintf("wifi: send queues %d and %d\n", mld_qid[0], mld_qid[1]);
    return true;
}

static void mld_rate_table(void)
{
    uint8_t c[0x1c];
    memset(c, 0, sizeof(c));
    bool ht = assoc_id && joined.ht;
    c[0x05] = ht ? 1 : 0;
    c[0x06] = 3;
    c[0x07] = ht && (joined.ht_info & 0x20) ? 1 : 0;
    static const int rates[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
    uint16_t legacy = 0;
    const uint8_t *lists[2] = { joined.rates, joined.extended };
    for (int l = 0; l < 2; l++)
        for (int i = 0; i < lists[l][1]; i++)
            for (int k = 0; k < 12; k++)
                if ((lists[l][2 + i] & 0x7f) == rates[k] && !(high_band() && k < 4))
                    legacy |= (uint16_t)(1u << k);
    if (!legacy)
        legacy = high_band() ? 0x0ff0 : 0x0fff;
    put16(c + 0x0a, legacy);
    if (ht) {
        put16(c + 0x0c, 0xff);
        if (joined.streams >= 2)
            put16(c + 0x12, 0xff);
    }
    send_command(5, 0x0f, c, sizeof(c), 0, 0, 500);
}

static void mld_protect(void)
{
    uint8_t c[0x18];
    memset(c, 0, sizeof(c));
    put32(c + 0x04, 1);
    put32(c + 0x0c, 878);
    te_started = false;
    send_command(3, 0x05, c, sizeof(c), 0, 0, 500);
}

static void mld_finish_association(void)
{
    mld_mac_config(2, false, 0, 0x0c);
    mld_link_config(2, 0xfe, true, 0, true);
    mld_rate_table();
    mld_station(true, assoc_id);
    mld_mac_config(2, true, assoc_id, 0x04);
    kprintf("wifi: associated with %s, id %d\n", joined.ssid, assoc_id);
}

static int mld_key(uint16_t flags, const uint8_t *key)
{
    uint8_t c[0x50];
    memset(c, 0, sizeof(c));
    put32(c + 0x00, key ? 1 : 3);
    put32(c + 0x04, 1);
    put32(c + 0x08, (uint32_t)(flags >> 8) & 3);
    put32(c + 0x0c, (flags & 0x4000) ? 0x42 : 0x02);
    if (key)
        memcpy(c + 0x10, key, 16);
    return send_command(5, 0x18, c, sizeof(c), 0, 0, 500);
}

static void mld_teardown(void)
{
    static const uint8_t tids[2] = { 0, 15 };
    for (int slot = 0; slot < 2; slot++) {
        if (mld_qid[slot] < 0)
            continue;
        uint8_t c[0x24];
        memset(c, 0, sizeof(c));
        put32(c + 0x00, 1);
        put32(c + 0x04, 1);
        put32(c + 0x08, tids[slot]);
        send_command(5, 0x17, c, sizeof(c), 0, 0, 500);
        mld_qid[slot] = -1;
    }
    uint8_t remove[4] = { 0, 0, 0, 0 };
    send_command(3, 0x0c, remove, sizeof(remove), 0, 0, 500);
    mld_mac_config(2, false, 0, 0x0c);
    mld_link_config(2, 0x01, false, 0, false);
    mld_link_config(2, 0x00, false, 0xffffffff, false);
    uint8_t phy[0x20];
    memset(phy, 0, sizeof(phy));
    put32(phy + 0x04, 3);
    send_command(0, 0x08, phy, sizeof(phy), 0, 0, 500);
}

static void mld_probe(uint8_t *request, size_t at)
{
    uint8_t *buffer = request + at + 20;
    static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    buffer[0] = 0x40;
    memcpy(buffer + 4, broadcast, 6);
    memcpy(buffer + 10, mac_address, 6);
    memcpy(buffer + 16, broadcast, 6);
    static const uint8_t low_band[] = { 0x01, 0x08, 0x02, 0x04, 0x0b, 0x16, 0x0c, 0x12, 0x18,
                                        0x24, 0x32, 0x04, 0x30, 0x48, 0x60, 0x6c };
    static const uint8_t high_band_rates[] = { 0x01, 0x08, 0x0c, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6c };
    memcpy(buffer + 26, low_band, sizeof(low_band));
    memcpy(buffer + 26 + sizeof(low_band), high_band_rates, sizeof(high_band_rates));
    uint8_t *h = request + at;
    put16(h + 0, 0);
    put16(h + 2, 26);
    put16(h + 4, 26);
    put16(h + 6, (uint16_t)sizeof(low_band));
    put16(h + 8, (uint16_t)(26 + sizeof(low_band)));
    put16(h + 10, (uint16_t)sizeof(high_band_rates));
    put16(h + 16, (uint16_t)(26 + sizeof(low_band) + sizeof(high_band_rates)));
}

static size_t mld_scan_request(uint8_t *r)
{
    size_t size = 0x794;
    memset(r, 0, size);
    put32(r + 0x04, 6);
    put16(r + 0x08, 0x0082);
    r[0x0c] = 10;
    r[0x0d] = 10;
    r[0x0e] = 2;
    r[0x0f] = 8;
    r[0x10] = 10;
    put16(r + 0x12, 300);
    put32(r + 0x24, 6);
    r[0x28] = 110;
    r[0x29] = 110;
    r[0x2c] = 0x20;
    r[0x2d] = (uint8_t)sizeof(scan_channels);
    r[0x2e] = 10;
    r[0x2f] = 2;
    for (size_t i = 0; i < sizeof(scan_channels); i++) {
        uint8_t *entry = r + 0x30 + i * 8;
        uint32_t band = scan_channels[i] <= 14 ? 1 : 0;
        put32(entry, 1 | (mld_gen3 ? band << 30 : 0));
        entry[4] = scan_channels[i];
        entry[5] = mld_gen3 ? 0 : (uint8_t)band;
        entry[6] = 1;
    }
    r[0x24a] = 1;
    mld_probe(r, 0x254);
    return size;
}

static bool load_pnvm(void)
{
    char name[96];
    str_copy(name, mld_firmware, sizeof(name));
    char *dash = 0;
    for (char *c = name; *c; c++)
        if (*c == '-')
            dash = c;
    if (!dash)
        return false;
    str_copy(dash, ".pnvm", sizeof(name) - (size_t)(dash - name));
    struct file_node *file = fs_find(name);
    if (!file)
        return false;
    if (!alloc_once(&pnvm_array, 512))
        return false;
    uint64_t *array = pnvm_array.virt;
    memset(array, 0, 512);
    const uint8_t *data = file->data;
    size_t size = file->size;
    bool in_section = false;
    int count = 0;
    uint32_t total = 0;
    uint32_t mac_type = (hw_rev >> 4) & 0xfff;
    uint32_t rf_type = (rf_id >> 12) & 0xfff;
    for (size_t offset = 0; offset + 8 <= size;) {
        uint32_t type = le32(data + offset);
        uint32_t length = le32(data + offset + 4);
        const uint8_t *value = data + offset + 8;
        if (offset + 8 + length > size)
            break;
        if (type == 64 && length >= 12) {
            if (count)
                break;
            in_section = le32(value) == alive_sku[0] && le32(value + 4) == alive_sku[1] &&
                         le32(value + 8) == alive_sku[2];
        } else if (in_section && type == 58 && length >= 4) {
            if (rf_id && (le16(value) != mac_type || le16(value + 2) != rf_type))
                in_section = false;
        } else if (in_section && type == 19 && length > 4 && le32(value) != 0xddddeeee && count < 8) {
            if (!alloc_once(&pnvm_blocks[count], length - 4))
                return false;
            memcpy(pnvm_blocks[count].virt, value + 4, length - 4);
            array[count] = pnvm_blocks[count].phys;
            total += length - 4;
            count++;
        }
        offset += 8 + ((length + 3) & ~3u);
    }
    if (!count)
        return false;
    struct prph_scratch *s = scratch.virt;
    s->pnvm_base = pnvm_array.phys;
    s->pnvm_size = total;
    kprintf("wifi: pnvm %d parts, %u bytes\n", count, total);
    return true;
}

static void soc_values(uint32_t *flags, uint32_t *latency)
{
    switch (chip->device) {
    case 0x2723:
        *flags = 1;
        *latency = 0;
        break;
    case 0x34f0:
    case 0x3df0:
    case 0x4df0:
        *flags = 0xc;
        *latency = 1820;
        break;
    case 0x51f0:
    case 0x51f1:
    case 0x54f0:
    case 0x7a70:
    case 0x43f0:
    case 0xa0f0:
        *flags = 0xa;
        *latency = 12000;
        break;
    default:
        *flags = 4;
        *latency = 500;
        break;
    }
}

static bool mld_configure(char *step, size_t step_size)
{
    if (!command_ok("echo", step, step_size, send_command(0, 0x03, 0, 0, 0, 0, 500)))
        return false;
    uint8_t word[4] = { 2, 0, 0, 0 };
    init_complete = false;
    if (!command_ok("init setup", step, step_size, send_command(2, 0x03, word, 4, 0, 0, 1000)))
        return false;
    word[0] = 0;
    if (!command_ok("nvm done", step, step_size, send_command(0x0c, 0x00, word, 4, 0, 0, 1000)))
        return false;
    if (!wait_for(&init_complete, 2000)) {
        format(step, step_size, "the firmware did not finish starting %s", last_error);
        return false;
    }
    static uint8_t nvm[0x200];
    if (send_command(0x0c, 0x02, word, 4, nvm, sizeof(nvm), 1000) >= 0x14)
        kprintf("wifi: nvm chains tx %x rx %x, bands %x\n", le32(nvm + 0x0c), le32(nvm + 0x10), le32(nvm + 0x08));
    if (!read_mac_csr()) {
        format(step, step_size, "could not read the Wi-Fi address");
        return false;
    }
    kprintf("wifi: address %x:%x:%x:%x:%x:%x\n", mac_address[0], mac_address[1], mac_address[2], mac_address[3],
            mac_address[4], mac_address[5]);
    uint8_t antennas[4] = { 3, 0, 0, 0 };
    if (!command_ok("antenna setup", step, step_size, send_command(0, 0x98, antennas, 4, 0, 0, 500)))
        return false;
    send_coex();
    uint8_t soc[8];
    uint32_t flags, latency;
    soc_values(&flags, &latency);
    put32(soc, flags);
    put32(soc + 4, latency);
    send_command(2, 0x01, soc, sizeof(soc), 0, 0, 500);
    uint8_t mcc[28];
    memset(mcc, 0, sizeof(mcc));
    put16(mcc, 0x5a5a);
    mcc[2] = 0x10;
    static uint8_t mcc_reply[0x200];
    if (!command_ok("region setup", step, step_size,
                    send_command(0, 0xc8, mcc, sizeof(mcc), mcc_reply, sizeof(mcc_reply), 1000)))
        return false;
    uint8_t config[12] = { 0, 0, 0, 0, 3, 0, 0, 0, 3, 0, 0, 0 };
    if (!command_ok("scan setup", step, step_size, send_command(1, 0x0c, config, sizeof(config), 0, 0, 500)))
        return false;
    if (!command_ok("interface setup", step, step_size, mld_mac_config(1, false, 0, 0x0c)) ||
        !command_ok("link setup", step, step_size, mld_link_config(1, 0, false, 0xffffffff, false)))
        return false;
    return true;
}

static const char *mld_pick_firmware(const struct pci_device *dev)
{
    if (chip->family == FAMILY_GEN3) {
        uint32_t subsystem = pci_read(dev, 0x2c) >> 16;
        if (chip->device == 0x2725 && subsystem != 0x0090)
            return "system/firmware/iwlwifi-ty-a0-gf-a0-89.ucode";
        return "system/firmware/iwlwifi-so-a0-gf-a0-89.ucode";
    }
    if (chip->device == 0x2723)
        return "system/firmware/iwlwifi-cc-a0-77.ucode";
    uint32_t rf_type = (rf_id >> 12) & 0xfff;
    if (rf_type == 0x105 || rf_type == 0x108)
        return 0;
    uint32_t mac = (hw_rev >> 4) & 0xfff;
    if (mac == 0x35)
        return "system/firmware/iwlwifi-QuZ-a0-hr-b0-77.ucode";
    if ((hw_rev & 0xf) >= 2)
        return "system/firmware/iwlwifi-Qu-c0-hr-b0-77.ucode";
    return "system/firmware/iwlwifi-Qu-b0-hr-b0-77.ucode";
}

static bool mld_rings(void)
{
    mld_cmdq_size = mld_gen3 ? 128 : 32;
    if (!alloc_once(&mld_cmdq, (size_t)mld_cmdq_size * 256) || !alloc_once(&rx_status, PAGE_SIZE) ||
        !alloc_once(&cmd_buffers, CMD_SLOTS * CMD_SLOT_BYTES) || !alloc_once(&data_slots, TX_SLOTS * TX_SLOT_BYTES) ||
        !alloc_once(&mgmt_slots, TX_SLOTS * TX_SLOT_BYTES))
        return false;
    memset(mld_cmdq.virt, 0, (size_t)mld_cmdq_size * 256);
    memset(rx_status.virt, 0, PAGE_SIZE);
    for (int i = 0; i < RX_BUFFERS; i++)
        if (!alloc_once(&rx_buffers[i], PAGE_SIZE))
            return false;
    if (mld_gen3) {
        if (!alloc_once(&rx_free_ring, RX_BUFFERS * sizeof(struct rx_free_desc)) ||
            !alloc_once(&rx_used_ring, RX_BUFFERS * sizeof(struct rx_used_desc)))
            return false;
        struct rx_free_desc *ring = rx_free_ring.virt;
        for (int i = 0; i < RX_BUFFERS; i++) {
            ring[i].rbid = (uint16_t)(i + 1);
            ring[i].address = rx_buffers[i].phys;
        }
        memset(rx_used_ring.virt, 0, RX_BUFFERS * sizeof(struct rx_used_desc));
    } else {
        if (!alloc_once(&g2_free, RX_BUFFERS * 8) || !alloc_once(&g2_used, RX_BUFFERS * 4))
            return false;
        uint64_t *ring = g2_free.virt;
        for (int i = 0; i < RX_BUFFERS; i++)
            ring[i] = (rx_buffers[i].phys & ~0xfffull) | (uint64_t)(i + 1);
        memset(g2_used.virt, 0, RX_BUFFERS * 4);
    }
    mld_rx_read = 0;
    mld_rx_write = RX_BUFFERS - 1;
    mld_cmd_ptr = 0;
    return true;
}

static bool mld_place(uint8_t *base, size_t umac_at, size_t lmac_at, size_t paging_at)
{
    uint64_t *umac = (uint64_t *)(base + umac_at);
    uint64_t *lmac = (uint64_t *)(base + lmac_at);
    uint64_t *paging = (uint64_t *)(base + paging_at);
    int lmac_count = count_sections(0);
    int umac_count = count_sections(lmac_count + 1);
    int paging_count = count_sections(lmac_count + umac_count + 2);
    if (lmac_count > DRAM_ENTRIES || umac_count > DRAM_ENTRIES || paging_count > DRAM_ENTRIES)
        return false;
    for (int i = 0; i < lmac_count; i++)
        if (!place_section(&sections[i], &lmac[i]))
            return false;
    for (int i = 0; i < umac_count; i++)
        if (!place_section(&sections[lmac_count + 1 + i], &umac[i]))
            return false;
    for (int i = 0; i < paging_count; i++)
        if (!place_section(&sections[lmac_count + umac_count + 2 + i], &paging[i]))
            return false;
    kprintf("wifi: firmware has %d lmac, %d umac and %d paging sections\n", lmac_count, umac_count, paging_count);
    return true;
}

static bool mld_context(void)
{
    if (mld_gen3) {
        if (!alloc_once(&scratch, sizeof(struct prph_scratch)) || !alloc_once(&prph_info, PAGE_SIZE) ||
            !alloc_once(&context, sizeof(struct context_info)) || !iml || !alloc_once(&iml_copy, iml_length))
            return false;
        memset(scratch.virt, 0, sizeof(struct prph_scratch));
        memset(prph_info.virt, 0, PAGE_SIZE);
        memset(context.virt, 0, sizeof(struct context_info));
        struct prph_scratch *s = scratch.virt;
        s->mac_id = (uint16_t)hw_rev;
        s->size = (uint16_t)(sizeof(struct prph_scratch) / 4);
        s->control_flags = SCRATCH_RB_SIZE_4K | SCRATCH_MTR_MODE | SCRATCH_MTR_FORMAT_256B;
        s->free_rbd_addr = rx_free_ring.phys;
        if (!mld_place((uint8_t *)s, __builtin_offsetof(struct prph_scratch, umac_img),
                       __builtin_offsetof(struct prph_scratch, lmac_img),
                       __builtin_offsetof(struct prph_scratch, virtual_img)))
            return false;
        struct context_info *c = context.virt;
        c->prph_info_base = prph_info.phys;
        c->prph_scratch_base = scratch.phys;
        c->prph_scratch_size = sizeof(struct prph_scratch);
        c->cr_head_idx_base = rx_status.phys;
        c->tr_tail_idx_base = prph_info.phys + PAGE_SIZE / 2;
        c->cr_tail_idx_base = prph_info.phys + 3 * PAGE_SIZE / 4;
        c->mtr_base = mld_cmdq.phys;
        c->mcr_base = rx_used_ring.phys;
        c->mtr_size = (uint16_t)(log2_of(mld_cmdq_size) - 3);
        c->mcr_size = (uint16_t)log2_of(RX_BUFFERS);
        memcpy(iml_copy.virt, iml, iml_length);
        return true;
    }
    if (!alloc_once(&g2_context, 0x700))
        return false;
    uint8_t *c = g2_context.virt;
    memset(c, 0, 0x700);
    put16(c + 0x00, (uint16_t)hw_rev);
    put16(c + 0x04, 0x1c0);
    put32(c + 0x08, 0x100 | (uint32_t)log2_of(RX_BUFFERS) << 4 | 4u << 9);
    put32(c + 0x18, (uint32_t)g2_free.phys);
    put32(c + 0x1c, (uint32_t)(g2_free.phys >> 32));
    put32(c + 0x20, (uint32_t)g2_used.phys);
    put32(c + 0x24, (uint32_t)(g2_used.phys >> 32));
    put32(c + 0x28, (uint32_t)rx_status.phys);
    put32(c + 0x2c, (uint32_t)(rx_status.phys >> 32));
    put32(c + 0x30, (uint32_t)mld_cmdq.phys);
    put32(c + 0x34, (uint32_t)(mld_cmdq.phys >> 32));
    c[0x38] = (uint8_t)(log2_of(mld_cmdq_size) - 3);
    return mld_place(c, 0x0c0, 0x2c0, 0x4c0);
}

static void boot_mld(const struct pci_device *dev)
{
    running_8000 = false;
    mld_mode = false;
    mld_gen3 = chip->family == FAMILY_GEN3;
    last_error[0] = 0;
    crash_reported = false;
    pnvm_done = false;
    alive_sku[0] = alive_sku[1] = alive_sku[2] = 0;
    mld_qid[0] = mld_qid[1] = -1;
    desc_size = mld_gen3 ? 0x40 : 0x30;
    desc_energy = mld_gen3 ? 0x28 : 0x20;
    desc_channel = mld_gen3 ? 0x2a : 0x22;
    desc_gp2 = mld_gen3 ? 0x2c : 0x24;
    pci_write(dev, 0x04, pci_read(dev, 0x04) | 0x406);
    regs = pci_map_bar(dev, 0, 0x4000);
    if (!regs) {
        wifi_set_state(WIFI_FAILED, "%s found, but its registers could not be mapped", chip->name);
        return;
    }
    hw_rev = read32(CSR_HW_REV);
    if (!prepare_card()) {
        wifi_set_state(WIFI_FAILED, "%s did not become ready", chip->name);
        return;
    }
    set_bits(0x088, 0x20);
    if (!mld_gen3) {
        uint32_t hpm = 0, wfpm = 0;
        if (read_prph(0xa03440, &hpm) && hpm != 0xffffffffu && (hpm & 0x1000) && read_prph(0xa04d00, &wfpm) &&
            !(wfpm & 0x1000))
            write_prph_old(0xa03440, hpm & ~0x1000u);
    }
    set_bits(0x020, 0x80);
    delay_us(6000);
    if (!prepare_card()) {
        wifi_set_state(WIFI_FAILED, "%s did not come back after a reset", chip->name);
        return;
    }
    write32(CSR_INT_MASK, 0);
    write32(CSR_INT, 0xffffffff);
    write32(CSR_FH_INT_STATUS, 0xffffffff);
    if (!(read32(CSR_GP_CNTRL) & GP_HW_RF_KILL_SW)) {
        wifi_set_state(WIFI_FAILED, "%s is switched off by the airplane mode switch", chip->name);
        return;
    }
    write32(CSR_UCODE_DRV_GP1_CLR, 0x2);
    write32(CSR_UCODE_DRV_GP1_CLR, 0x4);
    set_bits(0x03c, 0x2);
    if (chip->device == 0x2723)
        delay_us(2000);
    if (!power_up()) {
        wifi_set_state(WIFI_FAILED, "%s did not power up", chip->name);
        return;
    }
    rf_id = read32(0x09c);
    mld_firmware = mld_pick_firmware(dev);
    struct file_node *file = mld_firmware ? fs_find(mld_firmware) : 0;
    if (!file) {
        wifi_set_state(WIFI_FAILED, "%s found, but its firmware file is missing", chip->name);
        return;
    }
    char version[64];
    section_count = 0;
    iml = 0;
    memset(fw_capa, 0, sizeof(fw_capa));
    if (!parse_firmware(file->data, file->size, version, sizeof(version), TLV_SEC_RT, mld_gen3)) {
        wifi_set_state(WIFI_FAILED, "%s firmware file could not be read", chip->name);
        return;
    }
    kprintf("wifi: %s revision %x rf %x, firmware %s\n", chip->name, hw_rev, rf_id, version);
    if (mld_gen3)
        write_prph(0xd05c00, 0x01000000);
    else
        write_prph_old(0xa05c00, 0x01000000);
    if (!mld_gen3) {
        uint32_t sku = fw_phy_sku ? fw_phy_sku : 0x330018;
        uint32_t config = read32(CSR_HW_IF_CONFIG);
        config = (config & ~0xff0fu) | (hw_rev & 0xf) | (sku & 3) << 10 | ((sku >> 2) & 3) << 14 |
                 ((sku >> 4) & 3) << 12;
        write32(CSR_HW_IF_CONFIG, config);
    }
    *(volatile uint8_t *)(regs + 0x004) = 0x40;
    if (!mld_rings() || !mld_context()) {
        wifi_set_state(WIFI_FAILED, "%s: not enough memory for the firmware", chip->name);
        return;
    }
    set_bits(CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);
    mld_mode = true;
    alive_seen = false;
    alive_status = 0;
    write32(CSR_INT, 0xffffffff);
    write32(CSR_INT_MASK, 0x80000001u);
    if (mld_gen3) {
        write64(CSR_CTXT_INFO_ADDR, context.phys);
        write64(CSR_IML_DATA_ADDR, iml_copy.phys);
        write32(CSR_IML_SIZE_ADDR, iml_length);
        set_bits(CSR_CTXT_INFO_BOOT_CTRL, AUTO_FUNC_BOOT_ENA);
        write32(0x2808, 0x2);
        write_prph(0xd05c44, 1);
        for (int waited = 0; waited < 100000 && !(read32(0x2808) & 0x2); waited += 100) {
            read32(0x0dc);
            delay_us(100);
        }
    } else {
        write64(0x040, g2_context.phys);
        if (chip->device == 0x2723) {
            write32(0x0d4, 0x88fa88fa);
        } else {
            write_prph_old(0xa0348c, 0xf);
            write_prph_old(0xa03480, 0x88fa88fa);
        }
        write_prph_old(0xa05c44, 1);
    }
    uint32_t cause = 0;
    for (int waited = 0; waited < 2000000; waited += 100) {
        cause = read32(CSR_INT);
        if ((cause & (INT_ALIVE | INT_SW_ERR | INT_HW_ERR)) || (read32(0x2808) & 1))
            break;
        delay_us(100);
    }
    write32(CSR_INT, cause);
    write32(RFH_Q0_FRBDCB_WIDX_TRG, (RX_BUFFERS - 1) & ~7u);
    if (!wait_for(&alive_seen, 2000) || alive_status != 0xcafe) {
        mld_mode = false;
        wifi_set_state(WIFI_FAILED, "%s firmware did not start (cause %x, iml %x, status %x) %s", chip->name, cause,
                       read32(CSR_IML_RESP_ADDR), alive_status, last_error);
        return;
    }
    kprintf("wifi: firmware running, sku %x %x %x\n", alive_sku[0], alive_sku[1], alive_sku[2]);
    if (alive_sku[0] || alive_sku[1] || alive_sku[2]) {
        bool loaded = mld_gen3 && load_pnvm();
        if (mld_gen3 && !loaded) {
            mld_mode = false;
            wifi_set_state(WIFI_FAILED, "%s: its radio settings file (pnvm) is missing or does not match", chip->name);
            return;
        }
        if (mld_gen3)
            write_prph(0xd05c04, 0x00100000);
        else
            write_prph_old(0xa05c04, 0x00100000);
        if (!wait_for((bool *)&pnvm_done, 500) && mld_gen3)
            kprintf("wifi: no answer to the radio settings, going on\n");
    }
    char step[112];
    if (!mld_configure(step, sizeof(step))) {
        mld_mode = false;
        wifi_set_state(WIFI_FAILED, "%s setup: %s", chip->name, step);
        return;
    }
    running_8000 = true;
    wifi_set_state(WIFI_READY, "%s is ready. Press Scan to look for networks.", chip->name);
}

static bool gen1_family(void)
{
    return chip->family == FAMILY_8000 || chip->family == FAMILY_7000 || chip->family == FAMILY_9000 ||
           chip->family == FAMILY_GEN2 || chip->family == FAMILY_GEN3;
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
    if (!gen1_family()) {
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
    if (chip->family == FAMILY_GEN3 || chip->family == FAMILY_GEN2)
        boot_mld(found_device);
    else
        boot_8000(found_device);
}

int iwl_scan(void)
{
    if (chip && gen1_family())
        return iwl8000_scan();
    return -1;
}

void iwl_poll(void)
{
    if (chip && gen1_family())
        iwl8000_poll();
}

int iwl_connect(const char *ssid, const char *password)
{
    if (chip && gen1_family())
        return iwl8000_connect(ssid, password);
    return -1;
}

void iwl_disconnect(void)
{
    if (chip && gen1_family())
        iwl8000_disconnect();
}
