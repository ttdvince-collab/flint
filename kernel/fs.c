#include "kernel.h"

static struct file_node *files;

static size_t parse_octal(const char *text, size_t length)
{
    size_t value = 0;
    for (size_t i = 0; i < length && text[i] >= '0' && text[i] <= '7'; i++)
        value = value * 8 + (size_t)(text[i] - '0');
    return value;
}

void fs_init(const void *archive, size_t size)
{
    const uint8_t *cursor = archive;
    const uint8_t *end = cursor + size;
    while (cursor + 512 <= end && cursor[0]) {
        const char *header = (const char *)cursor;
        size_t length = parse_octal(header + 124, 12);
        char type = header[156];
        const char *name = header;
        if (name[0] == '.' && name[1] == '/')
            name += 2;
        if ((type == '0' || type == 0) && name[0] && cursor + 512 + length <= end) {
            struct file_node *node = fs_create(name);
            if (node) {
                fs_truncate(node);
                fs_write(node, 0, cursor + 512, length);
                node->dirty = false;
                node->owner = FLINT_ROOT;
                node->mode = FLINT_MODE_SHARED;
            }
        }
        cursor += 512 + ((length + 511) & ~(size_t)511);
    }
}

struct file_node *fs_find(const char *name)
{
    for (struct file_node *node = files; node; node = node->next)
        if (!strcmp(node->name, name))
            return node;
    return 0;
}

struct file_node *fs_create(const char *name)
{
    struct file_node *node = fs_find(name);
    if (node)
        return node;
    if (!name[0] || strlen(name) >= FLINT_NAME_MAX)
        return 0;
    node = kzalloc(sizeof(*node));
    if (!node)
        return 0;
    str_copy(node->name, name, sizeof(node->name));
    node->dirty = true;
    struct file_node **link = &files;
    while (*link && strcmp((*link)->name, name) < 0)
        link = &(*link)->next;
    node->next = *link;
    *link = node;
    return node;
}

bool fs_unlink(const char *name)
{
    for (struct file_node **link = &files; *link; link = &(*link)->next) {
        if (strcmp((*link)->name, name))
            continue;
        struct file_node *node = *link;
        *link = node->next;
        kfree(node->data);
        kfree(node);
        return true;
    }
    return false;
}

struct file_node *fs_entry(int index)
{
    struct file_node *node = files;
    while (node && index-- > 0)
        node = node->next;
    return node;
}

int fs_count(void)
{
    int count = 0;
    for (struct file_node *node = files; node; node = node->next)
        count++;
    return count;
}

size_t fs_read(struct file_node *node, size_t offset, void *buffer, size_t length)
{
    if (offset >= node->size)
        return 0;
    if (length > node->size - offset)
        length = node->size - offset;
    memcpy(buffer, node->data + offset, length);
    return length;
}

static bool reserve(struct file_node *node, size_t capacity)
{
    if (capacity <= node->capacity)
        return true;
    size_t grown = node->capacity ? node->capacity * 2 : 256;
    while (grown < capacity)
        grown *= 2;
    if (capacity > (1u << 20))
        grown = (capacity + capacity / 16 + 4095) & ~(size_t)4095;
    uint8_t *data = kmalloc(grown);
    if (!data)
        return false;
    memcpy(data, node->data, node->size);
    kfree(node->data);
    node->data = data;
    node->capacity = grown;
    return true;
}

size_t fs_write(struct file_node *node, size_t offset, const void *buffer, size_t length)
{
    if (!reserve(node, offset + length))
        return 0;
    if (offset > node->size)
        memset(node->data + node->size, 0, offset - node->size);
    memcpy(node->data + offset, buffer, length);
    if (offset + length > node->size)
        node->size = offset + length;
    node->dirty = true;
    return length;
}

void fs_truncate(struct file_node *node)
{
    node->size = 0;
    node->dirty = true;
}
