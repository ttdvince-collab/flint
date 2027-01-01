#include "kernel.h"

struct elf_header {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t program_offset;
    uint64_t section_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_entry_size;
    uint16_t program_count;
    uint16_t section_entry_size;
    uint16_t section_count;
    uint16_t section_names;
};

struct elf_program {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t align;
};

#define PT_LOAD 1

static bool valid_header(const struct elf_header *header, size_t size)
{
    return size >= sizeof(*header) && !memcmp(header->ident, "\x7f" "ELF", 4) && header->ident[4] == 2 &&
           header->type == 2 && header->machine == 0x3e && header->entry < USER_TOP &&
           header->program_entry_size == sizeof(struct elf_program) && header->program_offset <= size &&
           (uint64_t)header->program_count * sizeof(struct elf_program) <= size - header->program_offset;
}

bool elf_load(uint64_t space, const uint8_t *image, size_t size, uint64_t *entry, uint64_t *end)
{
    const struct elf_header *header = (const struct elf_header *)image;
    if (!valid_header(header, size))
        return false;
    const struct elf_program *programs = (const struct elf_program *)(image + header->program_offset);
    *end = 0;
    for (int i = 0; i < header->program_count; i++) {
        const struct elf_program *program = &programs[i];
        if (program->type != PT_LOAD)
            continue;
        if (program->offset > size || program->file_size > size - program->offset ||
            program->file_size > program->memory_size || program->vaddr >= USER_TOP ||
            program->memory_size >= USER_TOP - program->vaddr)
            return false;
        if (!vmm_map_fresh(space, program->vaddr, program->memory_size))
            return false;
        if (!vmm_copy_out(space, program->vaddr, image + program->offset, program->file_size))
            return false;
        if (program->vaddr + program->memory_size > *end)
            *end = program->vaddr + program->memory_size;
    }
    *entry = header->entry;
    return *end != 0;
}
