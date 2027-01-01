#include "kernel.h"

#define END_OF_CHAIN 0x0ffffff8u
#define CHAIN_END_MARK 0x0fffffffu
#define MAX_CLUSTERS 0x0ffffff5u
#define ENTRY_SIZE 32
#define ATTR_LONG_NAME 0x0f
#define ATTR_DIRECTORY 0x10
#define ATTR_VOLUME 0x08
#define MAX_LFN 20
#define FILE_LIMIT (8u << 20)
#define TOTAL_LIMIT (24u << 20)
#define UPDATE_LIMIT (48u << 20)
#define UPDATE_FILE "update.tar"
#define PREFIX "disk/"

struct position {
    uint32_t cluster;
    int index;
};

struct entry {
    char name[FLINT_NAME_MAX];
    char short_name[11];
    uint32_t cluster;
    uint32_t size;
    uint8_t attributes;
    struct position slots[MAX_LFN + 1];
    int slot_count;
};

static struct volume {
    struct block_device *dev;
    uint64_t start;
    uint32_t sector_size;
    uint32_t cluster_sectors;
    uint32_t cluster_bytes;
    uint32_t reserved;
    uint32_t fat_count;
    uint32_t fat_sectors;
    uint32_t root_cluster;
    uint32_t cluster_count;
    uint64_t data_start;
    uint32_t fsinfo;
    bool fsinfo_reset;
    uint32_t next_free;
} volume;

static bool mounted;
static uint8_t *cluster_buffer;
static uint8_t *fat_sector;
static uint32_t fat_cached = 0xffffffff;

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value)
{
    put16(p, (uint16_t)value);
    put16(p + 2, (uint16_t)(value >> 16));
}

static bool read_sectors(uint64_t sector, uint32_t count, void *buffer)
{
    return volume.dev->read(volume.dev, volume.start + sector, count, buffer);
}

static bool write_sectors(uint64_t sector, uint32_t count, const void *buffer)
{
    return volume.dev->write(volume.dev, volume.start + sector, count, buffer);
}

static uint64_t cluster_sector(uint32_t cluster)
{
    return volume.data_start + (uint64_t)(cluster - 2) * volume.cluster_sectors;
}

static bool read_cluster(uint32_t cluster, void *buffer)
{
    return read_sectors(cluster_sector(cluster), volume.cluster_sectors, buffer);
}

static bool write_cluster(uint32_t cluster, const void *buffer)
{
    return write_sectors(cluster_sector(cluster), volume.cluster_sectors, buffer);
}

static bool load_fat_sector(uint32_t sector)
{
    if (sector == fat_cached)
        return true;
    if (!read_sectors(volume.reserved + sector, 1, fat_sector))
        return false;
    fat_cached = sector;
    return true;
}

static uint32_t fat_get(uint32_t cluster)
{
    uint32_t offset = cluster * 4;
    if (!load_fat_sector(offset / volume.sector_size))
        return CHAIN_END_MARK;
    return get32(fat_sector + offset % volume.sector_size) & 0x0fffffff;
}

static bool fat_set(uint32_t cluster, uint32_t value)
{
    uint32_t offset = cluster * 4;
    uint32_t sector = offset / volume.sector_size;
    if (!load_fat_sector(sector))
        return false;
    uint8_t *slot = fat_sector + offset % volume.sector_size;
    put32(slot, (get32(slot) & 0xf0000000u) | (value & 0x0fffffff));
    for (uint32_t copy = 0; copy < volume.fat_count; copy++)
        if (!write_sectors(volume.reserved + copy * volume.fat_sectors + sector, 1, fat_sector))
            return false;
    return true;
}

static bool valid_cluster(uint32_t cluster)
{
    return cluster >= 2 && cluster < volume.cluster_count + 2;
}

static void forget_fsinfo(void)
{
    if (volume.fsinfo_reset || !volume.fsinfo || volume.fsinfo == 0xffff)
        return;
    uint8_t *sector = kmalloc(volume.sector_size);
    if (sector && read_sectors(volume.fsinfo, 1, sector) && get32(sector) == 0x41615252) {
        put32(sector + 488, 0xffffffff);
        put32(sector + 492, 0xffffffff);
        write_sectors(volume.fsinfo, 1, sector);
    }
    kfree(sector);
    volume.fsinfo_reset = true;
}

static uint32_t allocate_cluster(uint32_t previous)
{
    forget_fsinfo();
    for (uint32_t step = 0; step < volume.cluster_count; step++) {
        uint32_t cluster = 2 + (volume.next_free - 2 + step) % volume.cluster_count;
        if (fat_get(cluster))
            continue;
        if (!fat_set(cluster, CHAIN_END_MARK) || (previous && !fat_set(previous, cluster)))
            return 0;
        volume.next_free = cluster + 1 < volume.cluster_count + 2 ? cluster + 1 : 2;
        return cluster;
    }
    return 0;
}

static void free_chain(uint32_t cluster)
{
    forget_fsinfo();
    for (int guard = 0; valid_cluster(cluster) && guard < 1 << 22; guard++) {
        uint32_t next = fat_get(cluster);
        fat_set(cluster, 0);
        cluster = next;
    }
}

static void short_to_text(const uint8_t *raw, char *out)
{
    int used = 0;
    bool lower_base = raw[12] & 0x08;
    bool lower_ext = raw[12] & 0x10;
    for (int i = 0; i < 8 && raw[i] != ' '; i++)
        out[used++] = (char)(lower_base && raw[i] >= 'A' && raw[i] <= 'Z' ? raw[i] + 32 : raw[i]);
    if (raw[8] != ' ')
        out[used++] = '.';
    for (int i = 8; i < 11 && raw[i] != ' '; i++)
        out[used++] = (char)(lower_ext && raw[i] >= 'A' && raw[i] <= 'Z' ? raw[i] + 32 : raw[i]);
    out[used] = 0;
}

static int utf8_encode(uint32_t code, char *out)
{
    if (code < 0x80) {
        out[0] = (char)code;
        return 1;
    }
    if (code < 0x800) {
        out[0] = (char)(0xc0 | code >> 6);
        out[1] = (char)(0x80 | (code & 0x3f));
        return 2;
    }
    out[0] = (char)(0xe0 | code >> 12);
    out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
    out[2] = (char)(0x80 | (code & 0x3f));
    return 3;
}

static void long_name_part(const uint8_t *raw, uint16_t *units)
{
    static const int offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    int order = (raw[0] & 0x1f) - 1;
    if (order < 0 || order >= MAX_LFN)
        return;
    for (int i = 0; i < 13; i++)
        units[order * 13 + i] = get16(raw + offsets[i]);
}

static void units_to_text(const uint16_t *units, char *out, size_t size)
{
    size_t used = 0;
    for (int i = 0; i < MAX_LFN * 13 && units[i] && units[i] != 0xffff; i++) {
        char text[3];
        int length = utf8_encode(units[i], text);
        if (used + (size_t)length + 1 > size)
            break;
        memcpy(out + used, text, (size_t)length);
        used += (size_t)length;
    }
    out[used] = 0;
}

typedef bool (*entry_visitor)(const struct entry *entry, void *context);

static bool walk_root(entry_visitor visit, void *context)
{
    uint16_t units[MAX_LFN * 13];
    struct entry current;
    memset(&current, 0, sizeof(current));
    memset(units, 0, sizeof(units));
    int per_cluster = (int)(volume.cluster_bytes / ENTRY_SIZE);
    uint32_t cluster = volume.root_cluster;
    for (int guard = 0; valid_cluster(cluster) && guard < 65536; guard++) {
        if (!read_cluster(cluster, cluster_buffer))
            return false;
        for (int index = 0; index < per_cluster; index++) {
            const uint8_t *raw = cluster_buffer + index * ENTRY_SIZE;
            if (!raw[0])
                break;
            if (raw[0] == 0xe5) {
                current.slot_count = 0;
                memset(units, 0, sizeof(units));
                continue;
            }
            if (current.slot_count <= MAX_LFN)
                current.slots[current.slot_count++] = (struct position){ cluster, index };
            if (raw[11] == ATTR_LONG_NAME) {
                long_name_part(raw, units);
                continue;
            }
            memcpy(current.short_name, raw, 11);
            if (units[0])
                units_to_text(units, current.name, sizeof(current.name));
            else
                short_to_text(raw, current.name);
            current.attributes = raw[11];
            current.cluster = (uint32_t)get16(raw + 20) << 16 | get16(raw + 26);
            current.size = get32(raw + 28);
            if (!(raw[11] & ATTR_VOLUME) && !visit(&current, context))
                return true;
            current.slot_count = 0;
            memset(units, 0, sizeof(units));
            if (!read_cluster(cluster, cluster_buffer))
                return false;
        }
        cluster = fat_get(cluster);
    }
    return true;
}

struct search {
    const char *name;
    struct entry found;
    bool matched;
};

static bool match_name(const struct entry *entry, void *context)
{
    struct search *search = context;
    if (!strcmp(entry->name, search->name)) {
        search->found = *entry;
        search->matched = true;
    }
    return true;
}

static bool find_entry(const char *name, struct entry *out)
{
    struct search search = { .name = name };
    walk_root(match_name, &search);
    if (search.matched)
        *out = search.found;
    return search.matched;
}

static bool short_name_taken(const struct entry *entry, void *context)
{
    const uint8_t *candidate = context;
    if (!memcmp(entry->short_name, candidate, 11)) {
        ((uint8_t *)context)[11] = 1;
        return false;
    }
    return true;
}

static bool make_short_name(const char *name, uint8_t out[12])
{
    memset(out, ' ', 11);
    out[11] = 0;
    const char *dot = 0;
    for (const char *c = name; *c; c++)
        if (*c == '.')
            dot = c;
    int used = 0;
    for (const char *c = name; *c && c != dot && used < 6; c++) {
        char upper = *c >= 'a' && *c <= 'z' ? (char)(*c - 32) : *c;
        if ((upper >= 'A' && upper <= 'Z') || (upper >= '0' && upper <= '9'))
            out[used++] = (uint8_t)upper;
    }
    if (!used)
        out[used++] = '_';
    size_t base_length = dot ? (size_t)(dot - name) : strlen(name);
    size_t extension_length = dot ? strlen(dot + 1) : 0;
    bool plain = base_length >= 1 && base_length <= 8 && extension_length <= 3;
    for (const char *c = name; *c && plain; c++)
        if (c != dot && !((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') ||
                          *c == '_' || *c == '-'))
            plain = false;
    if (plain) {
        uint8_t exact[12];
        memset(exact, ' ', 11);
        exact[11] = 0;
        for (size_t i = 0; i < base_length; i++)
            exact[i] = (uint8_t)(name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i]);
        for (size_t i = 0; i < extension_length; i++)
            exact[8 + i] = (uint8_t)(dot[1 + i] >= 'a' && dot[1 + i] <= 'z' ? dot[1 + i] - 32 : dot[1 + i]);
        walk_root(short_name_taken, exact);
        if (!exact[11]) {
            memcpy(out, exact, 12);
            return true;
        }
    }
    for (int i = 0; dot && dot[1 + i] && i < 3; i++) {
        char upper = dot[1 + i] >= 'a' && dot[1 + i] <= 'z' ? (char)(dot[1 + i] - 32) : dot[1 + i];
        out[8 + i] = (uint8_t)((upper >= 'A' && upper <= 'Z') || (upper >= '0' && upper <= '9') ? upper : '_');
    }
    for (int number = 1; number < 100000; number++) {
        int digits = 1;
        for (int rest = number / 10; rest; rest /= 10)
            digits++;
        int at = used < 7 - digits ? used : 7 - digits;
        out[at++] = '~';
        for (int i = digits - 1, rest = number; i >= 0; i--, rest /= 10)
            out[at + i] = (uint8_t)('0' + rest % 10);
        at += digits;
        for (int i = at; i < 8; i++)
            out[i] = ' ';
        out[11] = 0;
        walk_root(short_name_taken, out);
        if (!out[11])
            return true;
    }
    return false;
}

static uint8_t short_checksum(const uint8_t *name)
{
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++)
        sum = (uint8_t)(((sum & 1) << 7) + (sum >> 1) + name[i]);
    return sum;
}

static int name_units(const char *name, uint16_t *units)
{
    int count = 0;
    const uint8_t *p = (const uint8_t *)name;
    while (*p && count < MAX_LFN * 13) {
        uint32_t code = *p++;
        if (code >= 0xe0 && p[0] && p[1]) {
            code = (code & 0x0f) << 12 | (uint32_t)(p[0] & 0x3f) << 6 | (p[1] & 0x3f);
            p += 2;
        } else if (code >= 0xc0 && p[0]) {
            code = (code & 0x1f) << 6 | (p[0] & 0x3f);
            p++;
        }
        units[count++] = (uint16_t)code;
    }
    return count;
}

static void fill_long_entry(uint8_t *raw, const uint16_t *units, int length, int order, bool last, uint8_t sum)
{
    static const int offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    memset(raw, 0, ENTRY_SIZE);
    raw[0] = (uint8_t)(order | (last ? 0x40 : 0));
    raw[11] = ATTR_LONG_NAME;
    raw[13] = sum;
    for (int i = 0; i < 13; i++) {
        int at = (order - 1) * 13 + i;
        uint16_t unit = at < length ? units[at] : at == length ? 0 : 0xffff;
        put16(raw + offsets[i], unit);
    }
}

static void civil_from_days(int64_t days, int *year, int *month, int *day)
{
    int64_t z = days + 719468;
    int64_t era = z / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *day = (int)(doy - (153 * mp + 2) / 5 + 1);
    *month = (int)(mp < 10 ? mp + 3 : mp - 9);
    *year = (int)(yoe + era * 400 + (*month <= 2));
}

static void stamp(uint8_t *raw)
{
    uint64_t now = clock_unix_time();
    int year, month, day;
    civil_from_days((int64_t)(now / 86400), &year, &month, &day);
    uint32_t seconds = (uint32_t)(now % 86400);
    uint16_t date = (uint16_t)((year - 1980) << 9 | month << 5 | day);
    uint16_t time = (uint16_t)((seconds / 3600) << 11 | (seconds / 60 % 60) << 5 | (seconds % 60) / 2);
    put16(raw + 14, time);
    put16(raw + 16, date);
    put16(raw + 18, date);
    put16(raw + 22, time);
    put16(raw + 24, date);
}

static bool find_free_run(int needed, struct position *start)
{
    int per_cluster = (int)(volume.cluster_bytes / ENTRY_SIZE);
    uint32_t cluster = volume.root_cluster;
    uint32_t last = cluster;
    for (int guard = 0; valid_cluster(cluster) && guard < 65536; guard++) {
        if (!read_cluster(cluster, cluster_buffer))
            return false;
        int run = 0;
        bool ended = false;
        for (int index = 0; index < per_cluster; index++) {
            uint8_t first = cluster_buffer[index * ENTRY_SIZE];
            ended = ended || first == 0;
            run = first == 0 || first == 0xe5 ? run + 1 : 0;
            if (run == needed) {
                *start = (struct position){ cluster, index - needed + 1 };
                return true;
            }
        }
        if (ended) {
            for (int index = 0; index < per_cluster; index++)
                if (!cluster_buffer[index * ENTRY_SIZE])
                    cluster_buffer[index * ENTRY_SIZE] = 0xe5;
            if (!write_cluster(cluster, cluster_buffer))
                return false;
        }
        last = cluster;
        cluster = fat_get(cluster);
    }
    uint32_t fresh = allocate_cluster(last);
    if (!fresh)
        return false;
    memset(cluster_buffer, 0, volume.cluster_bytes);
    if (!write_cluster(fresh, cluster_buffer))
        return false;
    *start = (struct position){ fresh, 0 };
    return true;
}

static bool create_entry(const char *name, uint32_t cluster, uint32_t size)
{
    uint16_t units[MAX_LFN * 13];
    int length = name_units(name, units);
    int long_count = (length + 12) / 13;
    uint8_t short_name[12];
    if (!make_short_name(name, short_name))
        return false;
    struct position start;
    if (!find_free_run(long_count + 1, &start) || !read_cluster(start.cluster, cluster_buffer))
        return false;
    uint8_t sum = short_checksum(short_name);
    for (int i = 0; i < long_count; i++) {
        int order = long_count - i;
        fill_long_entry(cluster_buffer + (start.index + i) * ENTRY_SIZE, units, length, order, i == 0, sum);
    }
    uint8_t *raw = cluster_buffer + (start.index + long_count) * ENTRY_SIZE;
    memset(raw, 0, ENTRY_SIZE);
    memcpy(raw, short_name, 11);
    raw[11] = 0x20;
    put16(raw + 20, (uint16_t)(cluster >> 16));
    put16(raw + 26, (uint16_t)cluster);
    put32(raw + 28, size);
    stamp(raw);
    return write_cluster(start.cluster, cluster_buffer);
}

static bool update_entry(const struct entry *entry, uint32_t cluster, uint32_t size)
{
    struct position where = entry->slots[entry->slot_count - 1];
    if (!read_cluster(where.cluster, cluster_buffer))
        return false;
    uint8_t *raw = cluster_buffer + where.index * ENTRY_SIZE;
    put16(raw + 20, (uint16_t)(cluster >> 16));
    put16(raw + 26, (uint16_t)cluster);
    put32(raw + 28, size);
    stamp(raw);
    return write_cluster(where.cluster, cluster_buffer);
}

static bool erase_entry(const struct entry *entry)
{
    for (int i = 0; i < entry->slot_count; i++) {
        struct position where = entry->slots[i];
        if (!read_cluster(where.cluster, cluster_buffer))
            return false;
        cluster_buffer[where.index * ENTRY_SIZE] = 0xe5;
        if (!write_cluster(where.cluster, cluster_buffer))
            return false;
    }
    return true;
}

static uint32_t write_chain(const uint8_t *data, size_t size)
{
    uint32_t first = 0;
    uint32_t previous = 0;
    for (size_t offset = 0; offset < size; offset += volume.cluster_bytes) {
        uint32_t cluster = allocate_cluster(previous);
        if (!cluster) {
            free_chain(first);
            return 0;
        }
        size_t length = size - offset < volume.cluster_bytes ? size - offset : volume.cluster_bytes;
        memset(cluster_buffer, 0, volume.cluster_bytes);
        memcpy(cluster_buffer, data + offset, length);
        if (!write_cluster(cluster, cluster_buffer)) {
            free_chain(first ? first : cluster);
            return 0;
        }
        first = first ? first : cluster;
        previous = cluster;
    }
    return first;
}

static bool valid_name(const char *name)
{
    if (!name[0] || strlen(name) > 200)
        return false;
    for (const char *c = name; *c; c++)
        if (*c == '/' || *c == '\\' || *c == ':' || *c == '*' || *c == '?' || *c == '"' || *c == '<' ||
            *c == '>' || *c == '|')
            return false;
    return true;
}

bool fat_save(const char *name, const uint8_t *data, size_t size)
{
    if (!mounted || !valid_name(name) || size > 0xffffffffu)
        return false;
    uint32_t cluster = size ? write_chain(data, size) : 0;
    if (size && !cluster)
        return false;
    struct entry entry;
    if (find_entry(name, &entry)) {
        if ((entry.attributes & ATTR_DIRECTORY) || !update_entry(&entry, cluster, (uint32_t)size)) {
            free_chain(cluster);
            return false;
        }
        free_chain(entry.cluster);
        return true;
    }
    if (!create_entry(name, cluster, (uint32_t)size)) {
        free_chain(cluster);
        return false;
    }
    return true;
}

bool fat_delete(const char *name)
{
    struct entry entry;
    bool deleted = false;
    while (mounted && find_entry(name, &entry)) {
        if ((entry.attributes & ATTR_DIRECTORY) || !erase_entry(&entry))
            return false;
        free_chain(entry.cluster);
        deleted = true;
    }
    return deleted;
}

struct loader {
    size_t total;
    int count;
};

static bool load_file(const struct entry *entry, void *context)
{
    struct loader *loader = context;
    bool update = !strcmp(entry->name, UPDATE_FILE);
    if ((entry->attributes & ATTR_DIRECTORY) || entry->size > (update ? UPDATE_LIMIT : FILE_LIMIT) ||
        (!update && loader->total + entry->size > TOTAL_LIMIT) || strlen(entry->name) + sizeof(PREFIX) > FLINT_NAME_MAX)
        return true;
    char path[FLINT_NAME_MAX];
    format(path, sizeof(path), PREFIX "%s", entry->name);
    struct file_node *node = fs_create(path);
    if (node) {
        node->owner = FLINT_ROOT;
        node->mode = FLINT_MODE_PUBLIC;
    }
    uint8_t *data = entry->size ? kmalloc(entry->size) : 0;
    if (!node || (entry->size && !data)) {
        kfree(data);
        return true;
    }
    size_t offset = 0;
    uint8_t *own_buffer = kmalloc(volume.cluster_bytes);
    uint32_t cluster = entry->cluster;
    while (own_buffer && offset < entry->size && valid_cluster(cluster)) {
        if (!read_sectors(cluster_sector(cluster), volume.cluster_sectors, own_buffer))
            break;
        size_t length = entry->size - offset < volume.cluster_bytes ? entry->size - offset : volume.cluster_bytes;
        memcpy(data + offset, own_buffer, length);
        offset += length;
        cluster = fat_get(cluster);
    }
    kfree(own_buffer);
    fs_truncate(node);
    fs_write(node, 0, data, offset);
    node->dirty = false;
    kfree(data);
    loader->total += update ? 0 : offset;
    loader->count++;
    return true;
}

static bool read_boot_sector(struct block_device *dev, uint64_t start)
{
    uint8_t *boot = kmalloc(dev->sector_size);
    if (!boot || !dev->read(dev, start, 1, boot)) {
        kfree(boot);
        return false;
    }
    volume = (struct volume){ .dev = dev, .start = start };
    volume.sector_size = get16(boot + 11);
    volume.cluster_sectors = boot[13];
    volume.reserved = get16(boot + 14);
    volume.fat_count = boot[16];
    volume.fat_sectors = get32(boot + 36);
    volume.root_cluster = get32(boot + 44);
    volume.fsinfo = get16(boot + 48);
    uint32_t total = get16(boot + 19) ? get16(boot + 19) : get32(boot + 32);
    kfree(boot);
    volume.cluster_bytes = volume.sector_size * volume.cluster_sectors;
    volume.data_start = volume.reserved + (uint64_t)volume.fat_count * volume.fat_sectors;
    if (volume.sector_size != dev->sector_size || !volume.cluster_sectors || !volume.fat_count ||
        total <= volume.data_start || volume.cluster_bytes > 65536)
        return false;
    volume.cluster_count = (uint32_t)((total - volume.data_start) / volume.cluster_sectors);
    uint64_t entries = (uint64_t)volume.fat_sectors * volume.sector_size / 4;
    if (entries < 3)
        return false;
    if (volume.cluster_count > entries - 2)
        volume.cluster_count = (uint32_t)(entries - 2);
    if (volume.cluster_count > MAX_CLUSTERS)
        volume.cluster_count = MAX_CLUSTERS;
    volume.next_free = 2;
    return true;
}

bool fat_mount(struct block_device *dev, uint64_t start)
{
    if (!read_boot_sector(dev, start))
        return false;
    cluster_buffer = kmalloc(volume.cluster_bytes);
    fat_sector = kmalloc(volume.sector_size);
    if (!cluster_buffer || !fat_sector)
        return false;
    fat_cached = 0xffffffff;
    mounted = true;
    struct loader loader = { 0, 0 };
    walk_root(load_file, &loader);
    kprintf("disk: FLINT volume on %s, %d files (%u KiB) loaded into disk/\n", dev->name, loader.count,
            (unsigned)(loader.total / 1024));
    return true;
}

static char lower_ascii(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool same_name(const char *a, const char *b)
{
    while (*a && lower_ascii(*a) == lower_ascii(*b)) {
        a++;
        b++;
    }
    return !*a && !*b;
}

static bool match_folded(const struct entry *entry, void *context)
{
    struct search *search = context;
    if (!same_name(entry->name, search->name))
        return true;
    search->found = *entry;
    search->matched = true;
    return false;
}

static bool find_in(uint32_t directory, const char *name, struct entry *out)
{
    uint32_t saved = volume.root_cluster;
    volume.root_cluster = directory;
    struct search search = { .name = name };
    walk_root(match_folded, &search);
    volume.root_cluster = saved;
    if (search.matched)
        *out = search.found;
    return search.matched;
}

static uint32_t make_folder(uint32_t parent, const char *name)
{
    uint32_t folder = allocate_cluster(0);
    if (!folder)
        return 0;
    memset(cluster_buffer, 0, volume.cluster_bytes);
    memcpy(cluster_buffer, ".          ", 11);
    cluster_buffer[11] = ATTR_DIRECTORY;
    put16(cluster_buffer + 20, (uint16_t)(folder >> 16));
    put16(cluster_buffer + 26, (uint16_t)folder);
    memcpy(cluster_buffer + ENTRY_SIZE, "..         ", 11);
    cluster_buffer[ENTRY_SIZE + 11] = ATTR_DIRECTORY;
    uint32_t up = parent == volume.root_cluster ? 0 : parent;
    put16(cluster_buffer + ENTRY_SIZE + 20, (uint16_t)(up >> 16));
    put16(cluster_buffer + ENTRY_SIZE + 26, (uint16_t)up);
    if (!write_cluster(folder, cluster_buffer))
        return 0;
    uint32_t saved = volume.root_cluster;
    volume.root_cluster = parent;
    bool created = create_entry(name, folder, 0);
    struct entry entry;
    bool found = created && find_entry(name, &entry);
    volume.root_cluster = saved;
    if (!found)
        return 0;
    struct position where = entry.slots[entry.slot_count - 1];
    if (!read_cluster(where.cluster, cluster_buffer))
        return 0;
    cluster_buffer[where.index * ENTRY_SIZE + 11] = ATTR_DIRECTORY;
    put32(cluster_buffer + where.index * ENTRY_SIZE + 28, 0);
    return write_cluster(where.cluster, cluster_buffer) ? folder : 0;
}

bool fat_mount_installed(struct block_device *dev, uint64_t start)
{
    if (mounted || !read_boot_sector(dev, start))
        return false;
    cluster_buffer = kmalloc(volume.cluster_bytes);
    fat_sector = kmalloc(volume.sector_size);
    if (!cluster_buffer || !fat_sector)
        return false;
    fat_cached = 0xffffffff;
    struct entry efi, limine, kernel, folder;
    if (!find_in(volume.root_cluster, "EFI", &efi) || !(efi.attributes & ATTR_DIRECTORY) ||
        !find_in(efi.cluster, "limine", &limine) || !(limine.attributes & ATTR_DIRECTORY) ||
        !find_in(limine.cluster, "flint.elf", &kernel))
        return false;
    uint32_t directory;
    if (find_in(volume.root_cluster, "flint", &folder) && (folder.attributes & ATTR_DIRECTORY))
        directory = folder.cluster;
    else
        directory = make_folder(volume.root_cluster, "flint");
    if (!directory)
        return false;
    volume.root_cluster = directory;
    mounted = true;
    struct loader loader = { 0, 0 };
    walk_root(load_file, &loader);
    kprintf("disk: using the flint folder on the EFI partition of %s, %d files (%u KiB) loaded into disk/\n",
            dev->name, loader.count, (unsigned)(loader.total / 1024));
    return true;
}

bool fat_owns(const char *path)
{
    return mounted && !strncmp(path, PREFIX, sizeof(PREFIX) - 1);
}

const char *fat_name(const char *path)
{
    return path + sizeof(PREFIX) - 1;
}

struct block_device *fat_device(void)
{
    return mounted ? volume.dev : 0;
}

bool fat_format(struct block_device *dev, uint64_t start, uint64_t sectors)
{
    uint32_t sector_size = dev->sector_size;
    uint64_t bytes = sectors * sector_size;
    uint32_t cluster_bytes = bytes < (8ull << 30) ? 4096 : bytes < (16ull << 30) ? 8192 : bytes < (32ull << 30) ? 16384 : 32768;
    if (cluster_bytes < sector_size)
        cluster_bytes = sector_size;
    uint32_t cluster_sectors = cluster_bytes / sector_size;
    if (sectors > 0xffffffffull)
        sectors = 0xffffffffull;
    uint32_t total = (uint32_t)sectors;
    uint32_t reserved = 32;
    uint32_t entries_per_sector = sector_size / 4;
    uint64_t numerator = (uint64_t)total - reserved;
    uint64_t denominator = (uint64_t)cluster_sectors * entries_per_sector + 2;
    uint32_t fat_sectors = (uint32_t)((numerator + denominator - 1) / denominator) + 1;
    uint8_t *buffer = kmalloc(256 * 1024);
    if (!buffer)
        return false;
    memset(buffer, 0, 256 * 1024);
    uint32_t chunk = (256 * 1024) / sector_size;
    uint64_t zero_end = reserved + 2ull * fat_sectors + cluster_sectors;
    for (uint64_t sector = 0; sector < zero_end; sector += chunk) {
        uint32_t count = zero_end - sector < chunk ? (uint32_t)(zero_end - sector) : chunk;
        if (!dev->write(dev, start + sector, count, buffer)) {
            kfree(buffer);
            return false;
        }
    }
    uint8_t *boot = buffer;
    memset(boot, 0, sector_size);
    boot[0] = 0xeb;
    boot[1] = 0x58;
    boot[2] = 0x90;
    memcpy(boot + 3, "FLINT   ", 8);
    put16(boot + 11, (uint16_t)sector_size);
    boot[13] = (uint8_t)cluster_sectors;
    put16(boot + 14, (uint16_t)reserved);
    boot[16] = 2;
    boot[21] = 0xf8;
    put16(boot + 24, 63);
    put16(boot + 26, 255);
    put32(boot + 28, (uint32_t)start);
    put32(boot + 32, total);
    put32(boot + 36, fat_sectors);
    put32(boot + 44, 2);
    put16(boot + 48, 1);
    put16(boot + 50, 6);
    boot[64] = 0x80;
    boot[66] = 0x29;
    uint32_t serial = (uint32_t)timer_ticks() * 2654435761u;
    put32(boot + 67, serial);
    memcpy(boot + 71, "FLINT      ", 11);
    memcpy(boot + 82, "FAT32   ", 8);
    boot[510] = 0x55;
    boot[511] = 0xaa;
    uint8_t *info = buffer + sector_size;
    memset(info, 0, sector_size);
    put32(info, 0x41615252);
    put32(info + 484, 0x61417272);
    put32(info + 488, 0xffffffff);
    put32(info + 492, 3);
    put32(info + 508, 0xaa550000);
    bool ok = dev->write(dev, start, 2, buffer) && dev->write(dev, start + 6, 2, buffer);
    uint8_t *fat = buffer + 2 * sector_size;
    memset(fat, 0, sector_size);
    put32(fat, 0x0ffffff8);
    put32(fat + 4, 0x0fffffff);
    put32(fat + 8, 0x0fffffff);
    ok = ok && dev->write(dev, start + reserved, 1, fat) && dev->write(dev, start + reserved + fat_sectors, 1, fat);
    kfree(buffer);
    kprintf("disk: formatted %s as FAT32, %u KiB clusters\n", dev->name, cluster_bytes / 1024);
    return ok;
}

bool fat_use(struct block_device *dev, uint64_t start)
{
    mounted = false;
    return fat_mount(dev, start);
}

static uint32_t folder_in(uint32_t parent, const char *name)
{
    struct entry entry;
    if (find_in(parent, name, &entry))
        return (entry.attributes & ATTR_DIRECTORY) ? entry.cluster : 0;
    return make_folder(parent, name);
}

bool fat_write_in(const char *first, const char *second, const char *name, const uint8_t *data, size_t size)
{
    if (!mounted)
        return false;
    uint32_t root = volume.root_cluster;
    uint32_t directory = root;
    if (first)
        directory = folder_in(directory, first);
    if (directory && second)
        directory = folder_in(directory, second);
    if (!directory)
        return false;
    uint32_t cluster = size ? write_chain(data, size) : 0;
    if (size && !cluster)
        return false;
    volume.root_cluster = directory;
    bool ok = create_entry(name, cluster, (uint32_t)size);
    volume.root_cluster = root;
    return ok;
}
