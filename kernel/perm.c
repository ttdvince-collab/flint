#include "kernel.h"

#define TABLE_NAME "disk/permissions.cfg"
#define TABLE_FILE "permissions.cfg"
#define LINE_MAX (FLINT_NAME_MAX + 32)

static const char *const protected_prefixes[] = { "bin/", "system/", "wallpapers/", 0 };
static const char *const root_files[] = { "disk/accounts.cfg", "disk/settings.cfg", "disk/permissions.cfg",
                                          "disk/wifi-networks.cfg", "disk/update.tar", SAFE_MODE_NODE,
                                          BOOT_MARK_NODE, "accounts.cfg", "settings.cfg",
                                          "wifi-networks.cfg", 0 };

static bool root_file(const char *name)
{
    for (int i = 0; root_files[i]; i++)
        if (!strcmp(name, root_files[i]))
            return true;
    return false;
}

bool perm_can_read(const struct file_node *node, uint32_t user)
{
    if (user == FLINT_ROOT)
        return true;
    if (root_file(node->name))
        return false;
    return node->owner == user ? (node->mode & FLINT_OWNER_READ) != 0 : (node->mode & FLINT_OTHER_READ) != 0;
}

bool perm_can_write(const struct file_node *node, uint32_t user)
{
    if (user == FLINT_ROOT)
        return true;
    if (root_file(node->name))
        return false;
    return node->owner == user ? (node->mode & FLINT_OWNER_WRITE) != 0 : (node->mode & FLINT_OTHER_WRITE) != 0;
}

bool perm_can_create(const char *path, uint32_t user)
{
    if (user == FLINT_ROOT)
        return true;
    if (root_file(path))
        return false;
    for (int i = 0; protected_prefixes[i]; i++)
        if (!strncmp(path, protected_prefixes[i], strlen(protected_prefixes[i])))
            return false;
    return true;
}

static uint32_t parse_number(const char **cursor)
{
    uint32_t value = 0;
    while (**cursor >= '0' && **cursor <= '9')
        value = value * 10 + (uint32_t)(*(*cursor)++ - '0');
    return value;
}

void perm_load(void)
{
    for (int i = 0; root_files[i]; i++) {
        struct file_node *node = fs_find(root_files[i]);
        if (node) {
            node->owner = FLINT_ROOT;
            node->mode = FLINT_MODE_PRIVATE;
        }
    }
    struct file_node *table = fs_find(TABLE_NAME);
    if (!table)
        return;
    const char *cursor = (const char *)table->data;
    const char *end = cursor + table->size;
    while (cursor < end) {
        const char *line = cursor;
        while (cursor < end && *cursor != '\n')
            cursor++;
        const char *line_end = cursor;
        if (cursor < end)
            cursor++;
        const char *p = line;
        uint32_t mode = parse_number(&p);
        if (p >= line_end || *p != ' ')
            continue;
        p++;
        uint32_t owner = parse_number(&p);
        if (p >= line_end || *p != ' ')
            continue;
        p++;
        char name[FLINT_NAME_MAX];
        size_t length = (size_t)(line_end - p) < sizeof(name) - 1 ? (size_t)(line_end - p) : sizeof(name) - 1;
        memcpy(name, p, length);
        name[length] = 0;
        struct file_node *node = fs_find(name);
        if (node && !root_file(name)) {
            node->owner = owner;
            node->mode = mode & FLINT_MODE_PUBLIC;
        }
    }
    kprintf("perm: loaded file owners from the disk\n");
}

void perm_save(void)
{
    struct file_node *table = fs_create(TABLE_NAME);
    if (!table)
        return;
    table->owner = FLINT_ROOT;
    table->mode = FLINT_MODE_PRIVATE;
    int count = fs_count();
    size_t size = (size_t)count * LINE_MAX;
    char *text = kmalloc(size);
    if (!text) {
        kprintf("perm: no memory for the owner table\n");
        return;
    }
    size_t used = 0;
    for (int i = 0; i < count; i++) {
        struct file_node *node = fs_entry(i);
        if (!node || !fat_owns(node->name) || root_file(node->name))
            continue;
        used += (size_t)format(text + used, size - used, "%u %u %s\n", node->mode, node->owner, node->name);
    }
    fs_truncate(table);
    fs_write(table, 0, text, used);
    table->dirty = false;
    if (!fat_save(TABLE_FILE, (const uint8_t *)text, used))
        kprintf("perm: could not save the owner table\n");
    kfree(text);
}
