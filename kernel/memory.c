#include <limine.h>

#include "kernel.h"

__attribute__((used, section(".limine_requests"))) static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST,
    .revision = 0,
};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST,
    .revision = 0,
};

#define ADDRESS_MASK 0x000ffffffffff000ULL
#define PTE_WRITE_THROUGH 8ULL
#define PTE_NO_CACHE 16ULL
#define PTE_HUGE 128ULL
#define MMIO_BASE 0xffffffff00000000ULL

static uint64_t hhdm_offset;
static uint8_t *bitmap;
static uint64_t page_count;
static uint64_t used_pages;
static uint64_t usable_pages;
static uint64_t search_hint;
static uint64_t kernel_space;

void *phys_to_virt(uint64_t phys)
{
    return (void *)(phys + hhdm_offset);
}

static bool page_used(uint64_t page)
{
    return bitmap[page / 8] & (1 << (page % 8));
}

static void set_page(uint64_t page, bool used)
{
    if (used)
        bitmap[page / 8] |= 1 << (page % 8);
    else
        bitmap[page / 8] &= ~(1 << (page % 8));
}

void pmm_init(void)
{
    struct limine_memmap_response *memmap = memmap_request.response;
    if (!memmap || !hhdm_request.response)
        panic("bootloader gave no memory map");
    hhdm_offset = hhdm_request.response->offset;
    uint64_t highest = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (entry->type == LIMINE_MEMMAP_USABLE && entry->base + entry->length > highest)
            highest = entry->base + entry->length;
    }
    page_count = highest / PAGE_SIZE;
    uint64_t bitmap_bytes = (page_count + 7) / 8;
    for (uint64_t i = 0; i < memmap->entry_count && !bitmap; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (entry->type == LIMINE_MEMMAP_USABLE && entry->length >= bitmap_bytes)
            bitmap = phys_to_virt(entry->base);
    }
    if (!bitmap)
        panic("no room for the page bitmap");
    memset(bitmap, 0xff, bitmap_bytes);
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (entry->type != LIMINE_MEMMAP_USABLE)
            continue;
        for (uint64_t page = entry->base / PAGE_SIZE; page < (entry->base + entry->length) / PAGE_SIZE; page++)
            set_page(page, false);
        usable_pages += entry->length / PAGE_SIZE;
    }
    uint64_t bitmap_phys = (uint64_t)bitmap - hhdm_offset;
    for (uint64_t page = 0; page < (bitmap_bytes + PAGE_SIZE - 1) / PAGE_SIZE; page++)
        set_page(bitmap_phys / PAGE_SIZE + page, true);
    set_page(0, true);
    used_pages = (bitmap_bytes + PAGE_SIZE - 1) / PAGE_SIZE + 1;
}

static struct spinlock pmm_lock;

static uint64_t allocate_pages(size_t pages)
{
    uint64_t run = 0;
    for (uint64_t offset = 0; offset < page_count; offset++) {
        uint64_t page = (search_hint + offset) % page_count;
        if (page == 0 || page_used(page)) {
            run = 0;
            continue;
        }
        run++;
        if (run == pages) {
            uint64_t first = page + 1 - pages;
            for (uint64_t i = first; i <= page; i++)
                set_page(i, true);
            used_pages += pages;
            search_hint = page + 1;
            memset(phys_to_virt(first * PAGE_SIZE), 0, pages * PAGE_SIZE);
            return first * PAGE_SIZE;
        }
    }
    return 0;
}

uint64_t pmm_alloc_contiguous(size_t pages)
{
    spin_lock(&pmm_lock);
    uint64_t phys = allocate_pages(pages);
    spin_unlock(&pmm_lock);
    return phys;
}

uint64_t pmm_alloc(void)
{
    return pmm_alloc_contiguous(1);
}

void pmm_free(uint64_t phys)
{
    uint64_t page = phys / PAGE_SIZE;
    spin_lock(&pmm_lock);
    if (page < page_count && page_used(page)) {
        set_page(page, false);
        used_pages--;
    }
    spin_unlock(&pmm_lock);
}

uint64_t pmm_total_bytes(void)
{
    return usable_pages * PAGE_SIZE;
}

uint64_t pmm_used_bytes(void)
{
    return used_pages * PAGE_SIZE;
}

void vmm_init(void)
{
    kernel_space = read_cr3() & ADDRESS_MASK;
}

uint64_t vmm_create_space(void)
{
    uint64_t space = pmm_alloc();
    if (!space)
        return 0;
    uint64_t *table = phys_to_virt(space);
    uint64_t *kernel_table = phys_to_virt(kernel_space);
    for (int i = 256; i < 512; i++)
        table[i] = kernel_table[i];
    return space;
}

static void free_table(uint64_t phys, int level)
{
    uint64_t *table = phys_to_virt(phys);
    for (int i = 0; i < 512; i++) {
        if (!(table[i] & PTE_PRESENT))
            continue;
        if (level > 1)
            free_table(table[i] & ADDRESS_MASK, level - 1);
        else
            pmm_free(table[i] & ADDRESS_MASK);
    }
    pmm_free(phys);
}

void vmm_destroy_space(uint64_t space)
{
    uint64_t *table = phys_to_virt(space);
    for (int i = 0; i < 256; i++)
        if (table[i] & PTE_PRESENT)
            free_table(table[i] & ADDRESS_MASK, 3);
    pmm_free(space);
}

static uint64_t *walk(uint64_t space, uint64_t virt, bool create)
{
    uint64_t *table = phys_to_virt(space);
    for (int shift = 39; shift > 12; shift -= 9) {
        uint64_t *entry = &table[(virt >> shift) & 0x1ff];
        if (*entry & PTE_HUGE)
            return 0;
        if (!(*entry & PTE_PRESENT)) {
            if (!create)
                return 0;
            uint64_t next = pmm_alloc();
            if (!next)
                return 0;
            *entry = next | PTE_PRESENT | PTE_WRITE | PTE_USER;
        }
        table = phys_to_virt(*entry & ADDRESS_MASK);
    }
    return &table[(virt >> 12) & 0x1ff];
}

bool vmm_map(uint64_t space, uint64_t virt, uint64_t phys, uint64_t flags)
{
    uint64_t *entry = walk(space, virt, true);
    if (!entry)
        return false;
    *entry = (phys & ADDRESS_MASK) | flags | PTE_PRESENT;
    return true;
}

void *vmm_map_mmio(uint64_t phys, size_t length)
{
    static uint64_t next = MMIO_BASE;
    uint64_t start = phys & ~0xfffULL;
    uint64_t virt = next;
    for (uint64_t page = start; page < phys + length; page += PAGE_SIZE) {
        if (!vmm_map(kernel_space, next, page, PTE_WRITE | PTE_WRITE_THROUGH | PTE_NO_CACHE))
            panic("cannot map mmio at %p", (void *)page);
        next += PAGE_SIZE;
    }
    return (void *)(virt + (phys & 0xfff));
}

uint64_t vmm_translate(uint64_t space, uint64_t virt)
{
    if (virt >= USER_TOP)
        return 0;
    uint64_t *entry = walk(space, virt, false);
    if (!entry || (*entry & (PTE_PRESENT | PTE_USER)) != (PTE_PRESENT | PTE_USER))
        return 0;
    return (*entry & ADDRESS_MASK) + (virt & 0xfff);
}

bool vmm_map_fresh(uint64_t space, uint64_t virt, size_t length)
{
    for (uint64_t page = virt & ~0xfffULL; page < virt + length; page += PAGE_SIZE) {
        if (vmm_translate(space, page))
            continue;
        uint64_t phys = pmm_alloc();
        if (!phys)
            return false;
        if (!vmm_map(space, page, phys, PTE_WRITE | PTE_USER)) {
            pmm_free(phys);
            return false;
        }
    }
    return true;
}

static bool copy_pages(uint64_t space, uint64_t virt, uint8_t *kernel, size_t length, bool out)
{
    while (length) {
        uint64_t phys = vmm_translate(space, virt);
        if (!phys)
            return false;
        size_t chunk = PAGE_SIZE - (virt & 0xfff);
        if (chunk > length)
            chunk = length;
        if (out)
            memcpy(phys_to_virt(phys), kernel, chunk);
        else
            memcpy(kernel, phys_to_virt(phys), chunk);
        virt += chunk;
        kernel += chunk;
        length -= chunk;
    }
    return true;
}

bool vmm_copy_out(uint64_t space, uint64_t virt, const void *src, size_t length)
{
    return copy_pages(space, virt, (uint8_t *)src, length, true);
}

bool vmm_copy_in(uint64_t space, void *dest, uint64_t virt, size_t length)
{
    return copy_pages(space, virt, dest, length, false);
}
