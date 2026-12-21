#include "kernel.h"

struct block {
    size_t size;
    bool free;
    struct block *next;
};

#define ALIGNMENT 16
#define HEADER ((sizeof(struct block) + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1))

static struct block *first_block;
static struct spinlock heap_lock;

void heap_init(size_t bytes)
{
    size_t pages = bytes / PAGE_SIZE;
    uint64_t phys = pmm_alloc_contiguous(pages);
    if (!phys)
        panic("cannot reserve %u KiB for the kernel heap", (unsigned)(bytes / 1024));
    first_block = phys_to_virt(phys);
    first_block->size = pages * PAGE_SIZE - HEADER;
    first_block->free = true;
    first_block->next = 0;
}

static void *allocate(size_t size)
{
    for (struct block *block = first_block; block; block = block->next) {
        if (!block->free || block->size < size)
            continue;
        if (block->size >= size + HEADER + ALIGNMENT) {
            struct block *rest = (struct block *)((uint8_t *)block + HEADER + size);
            rest->size = block->size - size - HEADER;
            rest->free = true;
            rest->next = block->next;
            block->next = rest;
            block->size = size;
        }
        block->free = false;
        return (uint8_t *)block + HEADER;
    }
    return 0;
}

void *kmalloc(size_t size)
{
    size = (size + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1);
    spin_lock(&heap_lock);
    void *pointer = allocate(size);
    spin_unlock(&heap_lock);
    return pointer;
}

void *kzalloc(size_t size)
{
    void *pointer = kmalloc(size);
    if (pointer)
        memset(pointer, 0, size);
    return pointer;
}

void kfree(void *pointer)
{
    if (!pointer)
        return;
    struct block *block = (struct block *)((uint8_t *)pointer - HEADER);
    spin_lock(&heap_lock);
    block->free = true;
    for (block = first_block; block; block = block->next) {
        while (block->free && block->next && block->next->free) {
            block->size += HEADER + block->next->size;
            block->next = block->next->next;
        }
    }
    spin_unlock(&heap_lock);
}
