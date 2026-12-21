#include "kernel.h"

enum {
    T_NONE = 0,
    T_INT = 1,
    T_STR = 2,
    T_BUF = 3,
    T_PKG = 4,
    T_FIELD = 5,
    T_DEVICE = 6,
    T_EVENT = 7,
    T_METHOD = 8,
    T_MUTEX = 9,
    T_REGION = 10,
    T_POWER = 11,
    T_PROCESSOR = 12,
    T_THERMAL = 13,
    T_BUFFIELD = 14,
    T_DEBUG = 16,
    T_REF = 20,
    T_SCOPE = 21,
};

enum { REF_NODE, REF_ELEMENT, REF_LOCAL, REF_ARG };
enum { FIELD_NORMAL, FIELD_INDEX, FIELD_BANK };
enum { FLOW_NONE, FLOW_RETURN, FLOW_BREAK, FLOW_CONTINUE };

struct node;

struct obj {
    uint8_t type;
    int refs;
    uint64_t integer;
    uint32_t length;
    uint8_t *bytes;
    struct obj **items;
    const uint8_t *code;
    uint32_t code_length;
    uint8_t args;
    struct obj *(*native)(struct obj **args);
    uint8_t space;
    uint64_t offset;
    uint64_t region_length;
    volatile uint8_t *mapped;
    struct node *owner;
    uint8_t kind;
    struct node *region;
    struct node *index;
    struct node *data;
    struct node *bank;
    uint64_t bank_value;
    uint32_t bit_offset;
    uint32_t bit_length;
    uint8_t flags;
    struct obj *target;
    struct node *target_node;
    int ref_kind;
};

struct node {
    char name[4];
    struct node *parent;
    struct node *child;
    struct node *next;
    struct obj *value;
};

struct frame {
    struct node *scope;
    struct obj *locals[8];
    struct obj *args[7];
    int flow;
    struct obj *result;
    int depth;
};

struct path {
    bool root;
    int parents;
    int count;
    char segs[16][4];
};

static struct node root_node = { { '\\', '_', '_', '_' }, 0, 0, 0, 0 };
static bool aml_error;
static uint64_t int_mask = ~0ull;
static uint64_t budget;
static uint16_t ec_data = 0x62;
static uint16_t ec_command = 0x66;
static struct node *ec_node;
static struct node *lid_node;
static struct node *battery_nodes[4];
static int battery_count;
static struct node *adapter_node;
static bool aml_ready;
static struct flint_power_status status;
static bool polling;
static int bad_opcode = -1;
static char missing_name[5];
static int poll_failures;

static struct obj *eval(struct frame *f, const uint8_t **p, const uint8_t *end);

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static struct obj *obj_new(int type)
{
    struct obj *o = kzalloc(sizeof(struct obj));
    if (!o) {
        aml_error = true;
        return 0;
    }
    o->type = (uint8_t)type;
    o->refs = 1;
    return o;
}

static struct obj *obj_hold(struct obj *o)
{
    if (o)
        o->refs++;
    return o;
}

static void obj_drop(struct obj *o)
{
    if (!o || --o->refs > 0)
        return;
    if (o->type == T_PKG)
        for (uint32_t i = 0; i < o->length; i++)
            obj_drop(o->items[i]);
    if (o->type == T_REF || o->type == T_BUFFIELD)
        obj_drop(o->target);
    kfree(o->items);
    kfree(o->bytes);
    kfree(o);
}

static struct obj *make_int(uint64_t value)
{
    struct obj *o = obj_new(T_INT);
    if (o)
        o->integer = value & int_mask;
    return o;
}

static struct obj *make_bytes(int type, const uint8_t *data, uint32_t length)
{
    struct obj *o = obj_new(type);
    if (!o)
        return 0;
    o->bytes = kzalloc(length + 1);
    if (!o->bytes) {
        kfree(o);
        aml_error = true;
        return 0;
    }
    if (data)
        memcpy(o->bytes, data, length);
    o->length = length;
    return o;
}

static struct obj *make_pkg(uint32_t count)
{
    struct obj *o = obj_new(T_PKG);
    if (!o)
        return 0;
    o->items = kzalloc((count ? count : 1) * sizeof(struct obj *));
    o->length = count;
    for (uint32_t i = 0; i < count; i++)
        o->items[i] = make_int(0);
    return o;
}

static struct obj *copy_value(struct obj *o)
{
    if (!o)
        return make_int(0);
    if (o->type == T_STR || o->type == T_BUF)
        return make_bytes(o->type, o->bytes, o->length);
    if (o->type == T_INT)
        return make_int(o->integer);
    return obj_hold(o);
}

static const uint8_t *pkg_length(const uint8_t *p, const uint8_t **end)
{
    uint8_t lead = p[0];
    int extra = lead >> 6;
    uint32_t length = extra ? lead & 0x0f : lead & 0x3f;
    for (int i = 0; i < extra; i++)
        length |= (uint32_t)p[1 + i] << (4 + 8 * i);
    *end = p + length;
    return p + 1 + extra;
}

static bool name_char(uint8_t c)
{
    return c == '\\' || c == '^' || c == '_' || (c >= 'A' && c <= 'Z') || c == 0x2e || c == 0x2f;
}

static const uint8_t *parse_path(const uint8_t *p, struct path *out)
{
    memset(out, 0, sizeof(*out));
    if (*p == '\\') {
        out->root = true;
        p++;
    }
    while (*p == '^') {
        out->parents++;
        p++;
    }
    int count = 0;
    if (*p == 0x2e) {
        count = 2;
        p++;
    } else if (*p == 0x2f) {
        count = p[1];
        p += 2;
    } else if (*p == 0) {
        p++;
    } else {
        count = 1;
    }
    for (int i = 0; i < count; i++) {
        if (i < 16)
            memcpy(out->segs[i], p, 4);
        p += 4;
    }
    out->count = count > 16 ? 16 : count;
    return p;
}

static struct node *child_named(struct node *parent, const char *name)
{
    for (struct node *n = parent->child; n; n = n->next)
        if (!memcmp(n->name, name, 4))
            return n;
    return 0;
}

static struct node *walk_path(struct node *start, const struct path *path, int count)
{
    struct node *n = start;
    for (int i = 0; i < count && n; i++)
        n = child_named(n, path->segs[i]);
    return n;
}

static struct node *path_base(struct node *scope, const struct path *path)
{
    struct node *base = path->root ? &root_node : scope;
    for (int i = 0; i < path->parents && base; i++)
        base = base->parent ? base->parent : base;
    return base;
}

static struct node *lookup(struct node *scope, const struct path *path)
{
    if (!path->count)
        return 0;
    struct node *base = path_base(scope, path);
    if (path->root || path->parents || path->count > 1)
        return walk_path(base, path, path->count);
    for (struct node *s = scope; s; s = s->parent) {
        struct node *n = child_named(s, path->segs[0]);
        if (n)
            return n;
    }
    return 0;
}

static struct node *create(struct node *scope, const struct path *path)
{
    if (!path->count)
        return 0;
    struct node *parent = walk_path(path_base(scope, path), path, path->count - 1);
    if (!parent)
        return 0;
    struct node *n = child_named(parent, path->segs[path->count - 1]);
    if (n)
        return n;
    n = kzalloc(sizeof(struct node));
    if (!n)
        return 0;
    memcpy(n->name, path->segs[path->count - 1], 4);
    n->parent = parent;
    n->next = parent->child;
    parent->child = n;
    return n;
}

static void set_node(struct node *n, struct obj *value)
{
    if (!n) {
        obj_drop(value);
        return;
    }
    obj_drop(n->value);
    n->value = value;
}

static void stall(uint64_t us)
{
    for (uint64_t i = 0; i < us; i++)
        inb(0x80);
}

static int ec_failures;

static bool ec_wait(uint8_t mask, bool set)
{
    if (ec_failures > 8)
        return false;
    for (int i = 0; i < 20000; i++) {
        bool on = (inb(ec_command) & mask) != 0;
        if (on == set)
            return true;
        inb(0x80);
    }
    ec_failures++;
    if (ec_failures > 8)
        kprintf("acpi: the embedded controller stopped answering\n");
    return false;
}

static uint8_t ec_read(uint8_t address)
{
    if (!ec_wait(2, false))
        return 0;
    outb(ec_command, 0x80);
    if (!ec_wait(2, false))
        return 0;
    outb(ec_data, address);
    if (!ec_wait(1, true))
        return 0;
    return inb(ec_data);
}

static void ec_write(uint8_t address, uint8_t value)
{
    if (!ec_wait(2, false))
        return;
    outb(ec_command, 0x81);
    if (!ec_wait(2, false))
        return;
    outb(ec_data, address);
    if (!ec_wait(2, false))
        return;
    outb(ec_data, value);
    ec_wait(2, false);
}

static uint64_t to_int(struct obj *o);
static struct obj *read_named(struct frame *f, struct node *n);
static struct obj *call_method(struct node *n, struct obj **args, int count, int depth);

static uint32_t pci_address(struct obj *region, uint64_t offset)
{
    uint64_t adr = 0;
    uint64_t bus = 0;
    for (struct node *n = region->owner ? region->owner->parent : 0; n; n = n->parent) {
        struct node *a = child_named(n, "_ADR");
        if (a) {
            struct obj *v = read_named(0, a);
            adr = to_int(v);
            obj_drop(v);
            break;
        }
    }
    (void)bus;
    uint32_t device = (uint32_t)(adr >> 16) & 0x1f;
    uint32_t function = (uint32_t)adr & 7;
    return 0x80000000u | device << 11 | function << 8 | ((uint32_t)offset & 0xfc);
}

static uint64_t region_read(struct obj *r, uint64_t offset, int width)
{
    uint64_t value = 0;
    switch (r->space) {
    case 0:
        if (!r->mapped) {
            if (r->region_length > (16u << 20) || !r->region_length)
                return 0;
            r->mapped = vmm_map_mmio(r->offset, (size_t)r->region_length);
        }
        if (offset + (uint64_t)width > r->region_length)
            return 0;
        if (width == 1)
            value = *(volatile uint8_t *)(r->mapped + offset);
        else if (width == 2)
            value = *(volatile uint16_t *)(r->mapped + offset);
        else if (width == 4)
            value = *(volatile uint32_t *)(r->mapped + offset);
        else
            value = *(volatile uint64_t *)(r->mapped + offset);
        return value;
    case 1: {
        uint16_t port = (uint16_t)(r->offset + offset);
        if (width == 1)
            return inb(port);
        if (width == 2) {
            uint16_t w;
            __asm__ volatile("inw %1, %0" : "=a"(w) : "Nd"(port));
            return w;
        }
        if (width == 4)
            return inl(port);
        return inl(port) | (uint64_t)inl((uint16_t)(port + 4)) << 32;
    }
    case 2: {
        uint64_t at = r->offset + offset;
        for (int i = 0; i < width; i++) {
            outl(0xcf8, pci_address(r, at + i));
            uint32_t dword = inl(0xcfc);
            value |= (uint64_t)((dword >> (((at + i) & 3) * 8)) & 0xff) << (8 * i);
        }
        return value;
    }
    case 3:
        for (int i = 0; i < width; i++)
            value |= (uint64_t)ec_read((uint8_t)(r->offset + offset + i)) << (8 * i);
        return value;
    default:
        return 0;
    }
}

static void region_write(struct obj *r, uint64_t offset, int width, uint64_t value)
{
    switch (r->space) {
    case 0:
        if (!r->mapped) {
            if (r->region_length > (16u << 20) || !r->region_length)
                return;
            r->mapped = vmm_map_mmio(r->offset, (size_t)r->region_length);
        }
        if (offset + (uint64_t)width > r->region_length)
            return;
        if (width == 1)
            *(volatile uint8_t *)(r->mapped + offset) = (uint8_t)value;
        else if (width == 2)
            *(volatile uint16_t *)(r->mapped + offset) = (uint16_t)value;
        else if (width == 4)
            *(volatile uint32_t *)(r->mapped + offset) = (uint32_t)value;
        else
            *(volatile uint64_t *)(r->mapped + offset) = value;
        return;
    case 1: {
        uint16_t port = (uint16_t)(r->offset + offset);
        if (width == 1)
            outb(port, (uint8_t)value);
        else if (width == 2)
            __asm__ volatile("outw %0, %1" : : "a"((uint16_t)value), "Nd"(port));
        else
            outl(port, (uint32_t)value);
        return;
    }
    case 2: {
        uint64_t at = r->offset + offset;
        for (int i = 0; i < width; i++) {
            uint32_t address = pci_address(r, at + i);
            outl(0xcf8, address);
            uint32_t dword = inl(0xcfc);
            int shift = (int)((at + i) & 3) * 8;
            dword = (dword & ~(0xffu << shift)) | (uint32_t)((value >> (8 * i)) & 0xff) << shift;
            outl(0xcf8, address);
            outl(0xcfc, dword);
        }
        return;
    }
    case 3:
        for (int i = 0; i < width; i++)
            ec_write((uint8_t)(r->offset + offset + i), (uint8_t)(value >> (8 * i)));
        return;
    default:
        return;
    }
}

static int access_width(uint8_t flags, uint8_t space)
{
    int access = flags & 0x0f;
    if (space == 3)
        return 1;
    switch (access) {
    case 2:
        return 2;
    case 3:
        return 4;
    case 4:
        return 8;
    default:
        return 1;
    }
}

static void write_field(struct obj *field, struct obj *value);

static uint64_t unit_read(struct obj *field, uint64_t byte_offset, int width)
{
    if (field->kind == FIELD_INDEX) {
        if (!field->index || !field->data)
            return 0;
        struct obj *at = make_int(byte_offset);
        write_field(field->index->value, at);
        obj_drop(at);
        struct obj *v = read_named(0, field->data);
        uint64_t result = to_int(v);
        obj_drop(v);
        return result;
    }
    if (!field->region || !field->region->value || field->region->value->type != T_REGION)
        return 0;
    if (field->kind == FIELD_BANK && field->bank) {
        struct obj *b = make_int(field->bank_value);
        write_field(field->bank->value, b);
        obj_drop(b);
    }
    return region_read(field->region->value, byte_offset, width);
}

static void unit_write(struct obj *field, uint64_t byte_offset, int width, uint64_t value)
{
    if (field->kind == FIELD_INDEX) {
        if (!field->index || !field->data)
            return;
        struct obj *at = make_int(byte_offset);
        write_field(field->index->value, at);
        obj_drop(at);
        struct obj *v = make_int(value);
        write_field(field->data->value, v);
        obj_drop(v);
        return;
    }
    if (!field->region || !field->region->value || field->region->value->type != T_REGION)
        return;
    if (field->kind == FIELD_BANK && field->bank) {
        struct obj *b = make_int(field->bank_value);
        write_field(field->bank->value, b);
        obj_drop(b);
    }
    region_write(field->region->value, byte_offset, width, value);
}

static uint8_t field_space(struct obj *field)
{
    if (field->kind == FIELD_INDEX)
        return 0xff;
    if (field->region && field->region->value && field->region->value->type == T_REGION)
        return field->region->value->space;
    return 0;
}

static struct obj *read_field(struct obj *field)
{
    if (!field || field->type != T_FIELD)
        return make_int(0);
    uint32_t bits = field->bit_length;
    uint32_t bytes = (bits + 7) / 8;
    uint8_t *out = kzalloc(bytes + 8);
    if (!out)
        return make_int(0);
    int width = access_width(field->flags, field_space(field));
    uint32_t unit_bits = (uint32_t)width * 8;
    uint64_t first = field->bit_offset / unit_bits * unit_bits;
    for (uint64_t unit = first; unit < (uint64_t)field->bit_offset + bits; unit += unit_bits) {
        uint64_t value = unit_read(field, unit / 8, width);
        for (uint32_t b = 0; b < unit_bits; b++) {
            uint64_t global = unit + b;
            if (global < field->bit_offset || global >= (uint64_t)field->bit_offset + bits)
                continue;
            uint32_t at = (uint32_t)(global - field->bit_offset);
            if ((value >> b) & 1)
                out[at / 8] |= (uint8_t)(1u << (at % 8));
        }
    }
    struct obj *result;
    if (bits <= 64) {
        uint64_t v = 0;
        for (uint32_t i = 0; i < bytes; i++)
            v |= (uint64_t)out[i] << (8 * i);
        result = make_int(v);
    } else {
        result = make_bytes(T_BUF, out, bytes);
    }
    kfree(out);
    return result;
}

static void write_field(struct obj *field, struct obj *value)
{
    if (!field || field->type != T_FIELD)
        return;
    uint32_t bits = field->bit_length;
    uint8_t source[256];
    memset(source, 0, sizeof(source));
    if (value && (value->type == T_BUF || value->type == T_STR)) {
        memcpy(source, value->bytes, value->length < sizeof(source) ? value->length : sizeof(source));
    } else {
        uint64_t v = to_int(value);
        for (int i = 0; i < 8; i++)
            source[i] = (uint8_t)(v >> (8 * i));
    }
    if (bits > sizeof(source) * 8)
        bits = sizeof(source) * 8;
    int width = access_width(field->flags, field_space(field));
    uint32_t unit_bits = (uint32_t)width * 8;
    int rule = (field->flags >> 5) & 3;
    uint64_t first = field->bit_offset / unit_bits * unit_bits;
    for (uint64_t unit = first; unit < (uint64_t)field->bit_offset + bits; unit += unit_bits) {
        bool whole = unit >= field->bit_offset && unit + unit_bits <= (uint64_t)field->bit_offset + bits;
        uint64_t current = 0;
        if (!whole) {
            if (rule == 1)
                current = ~0ull;
            else if (rule == 0)
                current = unit_read(field, unit / 8, width);
        }
        for (uint32_t b = 0; b < unit_bits; b++) {
            uint64_t global = unit + b;
            if (global < field->bit_offset || global >= (uint64_t)field->bit_offset + bits)
                continue;
            uint32_t at = (uint32_t)(global - field->bit_offset);
            if ((source[at / 8] >> (at % 8)) & 1)
                current |= 1ull << b;
            else
                current &= ~(1ull << b);
        }
        unit_write(field, unit / 8, width, current);
    }
}

static struct obj *read_buffer_field(struct obj *bf)
{
    struct obj *buffer = bf->target;
    if (!buffer || buffer->type != T_BUF)
        return make_int(0);
    uint64_t v = 0;
    uint32_t bits = bf->bit_length > 64 ? 64 : bf->bit_length;
    for (uint32_t i = 0; i < bits; i++) {
        uint32_t at = bf->bit_offset + i;
        if (at / 8 < buffer->length && ((buffer->bytes[at / 8] >> (at % 8)) & 1))
            v |= 1ull << i;
    }
    if (bf->bit_length > 64) {
        uint32_t bytes = (bf->bit_length + 7) / 8;
        uint32_t start = bf->bit_offset / 8;
        if (start + bytes > buffer->length)
            bytes = start < buffer->length ? buffer->length - start : 0;
        return make_bytes(T_BUF, buffer->bytes + start, bytes);
    }
    return make_int(v);
}

static void write_buffer_field(struct obj *bf, struct obj *value)
{
    struct obj *buffer = bf->target;
    if (!buffer || buffer->type != T_BUF)
        return;
    uint64_t v = to_int(value);
    uint32_t bits = bf->bit_length > 64 ? 64 : bf->bit_length;
    for (uint32_t i = 0; i < bits; i++) {
        uint32_t at = bf->bit_offset + i;
        if (at / 8 >= buffer->length)
            break;
        if ((v >> i) & 1)
            buffer->bytes[at / 8] |= (uint8_t)(1u << (at % 8));
        else
            buffer->bytes[at / 8] &= (uint8_t)~(1u << (at % 8));
    }
}

static struct obj *deref(struct obj *o)
{
    if (!o)
        return make_int(0);
    if (o->type == T_REF) {
        if (o->ref_kind == REF_ELEMENT && o->target) {
            struct obj *t = o->target;
            if (t->type == T_PKG && o->integer < t->length)
                return obj_hold(t->items[o->integer]);
            if ((t->type == T_BUF || t->type == T_STR) && o->integer < t->length)
                return make_int(t->bytes[o->integer]);
            return make_int(0);
        }
        if (o->ref_kind == REF_NODE && o->target_node)
            return read_named(0, o->target_node);
        if (o->target)
            return obj_hold(o->target);
        return make_int(0);
    }
    if (o->type == T_FIELD)
        return read_field(o);
    if (o->type == T_BUFFIELD)
        return read_buffer_field(o);
    return obj_hold(o);
}

static uint64_t to_int(struct obj *o)
{
    if (!o)
        return 0;
    if (o->type == T_INT)
        return o->integer;
    if (o->type == T_REF || o->type == T_FIELD || o->type == T_BUFFIELD) {
        struct obj *d = deref(o);
        uint64_t v = d && d != o && d->type != T_REF ? to_int(d) : 0;
        obj_drop(d);
        return v;
    }
    if (o->type == T_BUF) {
        uint64_t v = 0;
        for (uint32_t i = 0; i < o->length && i < 8; i++)
            v |= (uint64_t)o->bytes[i] << (8 * i);
        return v & int_mask;
    }
    if (o->type == T_STR) {
        uint64_t v = 0;
        const char *s = (const char *)o->bytes;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
            s += 2;
        for (; *s; s++) {
            int d = *s >= '0' && *s <= '9'   ? *s - '0'
                    : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10
                    : *s >= 'A' && *s <= 'F' ? *s - 'A' + 10
                                             : -1;
            if (d < 0)
                break;
            v = v * 16 + (uint64_t)d;
        }
        return v & int_mask;
    }
    return 0;
}

static struct obj *read_named(struct frame *f, struct node *n)
{
    (void)f;
    if (!n || !n->value)
        return make_int(0);
    struct obj *v = n->value;
    if (v->type == T_FIELD)
        return read_field(v);
    if (v->type == T_BUFFIELD)
        return read_buffer_field(v);
    if (v->type == T_METHOD)
        return call_method(n, 0, 0, 0);
    return obj_hold(v);
}

static struct obj *call_native_osi(struct obj **args)
{
    struct obj *a = args[0];
    if (!a || a->type != T_STR)
        return make_int(0);
    const char *s = (const char *)a->bytes;
    if (!memcmp(s, "Windows ", 8))
        return make_int(~0ull);
    if (!strcmp(s, "Module Device") || !strcmp(s, "Processor Device") || !strcmp(s, "3.0 Thermal Model") ||
        !strcmp(s, "Extended Address Space Descriptor") || !strcmp(s, "Processor Aggregator Device"))
        return make_int(~0ull);
    return make_int(0);
}

static void exec_list(struct frame *f, const uint8_t *p, const uint8_t *end);

static struct obj *call_method(struct node *n, struct obj **args, int count, int depth)
{
    struct obj *m = n ? n->value : 0;
    if (!m || m->type != T_METHOD || depth > 24 || aml_error)
        return make_int(0);
    if (m->native) {
        struct obj *none[7] = { 0 };
        return m->native(count ? args : none);
    }
    struct frame f;
    memset(&f, 0, sizeof(f));
    f.scope = n;
    f.depth = depth + 1;
    for (int i = 0; i < count && i < 7; i++)
        f.args[i] = obj_hold(args[i]);
    exec_list(&f, m->code, m->code + m->code_length);
    for (int i = 0; i < 8; i++)
        obj_drop(f.locals[i]);
    for (int i = 0; i < 7; i++)
        obj_drop(f.args[i]);
    struct obj *result = f.result ? f.result : make_int(0);
    return result;
}

struct target {
    int kind;
    struct node *node;
    int index;
    struct obj *ref;
};

enum { TGT_NONE, TGT_LOCAL, TGT_ARG, TGT_NODE, TGT_REF, TGT_DEBUG };

static const uint8_t *parse_target(struct frame *f, const uint8_t *p, const uint8_t *end, struct target *t)
{
    memset(t, 0, sizeof(*t));
    uint8_t op = *p;
    if (op == 0x00) {
        return p + 1;
    }
    if (op >= 0x60 && op <= 0x67) {
        t->kind = TGT_LOCAL;
        t->index = op - 0x60;
        return p + 1;
    }
    if (op >= 0x68 && op <= 0x6e) {
        t->kind = TGT_ARG;
        t->index = op - 0x68;
        return p + 1;
    }
    if (op == 0x5b && p[1] == 0x31) {
        t->kind = TGT_DEBUG;
        return p + 2;
    }
    if (name_char(op)) {
        struct path path;
        const uint8_t *after = parse_path(p, &path);
        struct node *n = lookup(f->scope, &path);
        if (n && n->value && n->value->type == T_METHOD) {
            struct obj *r = eval(f, &p, end);
            t->kind = TGT_REF;
            t->ref = r;
            return p;
        }
        t->kind = TGT_NODE;
        t->node = n;
        return after;
    }
    struct obj *r = eval(f, &p, end);
    t->kind = TGT_REF;
    t->ref = r;
    return p;
}

static void store_into_ref(struct obj *ref, struct obj *value)
{
    if (!ref)
        return;
    if (ref->type == T_REF) {
        if (ref->ref_kind == REF_ELEMENT && ref->target) {
            struct obj *t = ref->target;
            if (t->type == T_PKG && ref->integer < t->length) {
                obj_drop(t->items[ref->integer]);
                t->items[ref->integer] = copy_value(value);
            } else if ((t->type == T_BUF || t->type == T_STR) && ref->integer < t->length) {
                t->bytes[ref->integer] = (uint8_t)to_int(value);
            }
            return;
        }
        if (ref->ref_kind == REF_NODE && ref->target_node) {
            struct node *n = ref->target_node;
            if (n->value && n->value->type == T_FIELD)
                write_field(n->value, value);
            else if (n->value && n->value->type == T_BUFFIELD)
                write_buffer_field(n->value, value);
            else
                set_node(n, copy_value(value));
            return;
        }
    }
    if (ref->type == T_FIELD)
        write_field(ref, value);
    else if (ref->type == T_BUFFIELD)
        write_buffer_field(ref, value);
}

static void store(struct frame *f, struct target *t, struct obj *value)
{
    switch (t->kind) {
    case TGT_LOCAL:
        obj_drop(f->locals[t->index]);
        f->locals[t->index] = copy_value(value);
        break;
    case TGT_ARG:
        if (f->args[t->index] && f->args[t->index]->type == T_REF) {
            store_into_ref(f->args[t->index], value);
        } else {
            obj_drop(f->args[t->index]);
            f->args[t->index] = copy_value(value);
        }
        break;
    case TGT_NODE: {
        struct node *n = t->node;
        if (!n)
            break;
        struct obj *current = n->value;
        if (current && current->type == T_FIELD) {
            write_field(current, value);
        } else if (current && current->type == T_BUFFIELD) {
            write_buffer_field(current, value);
        } else if (current && current->type == T_INT && value && value->type != T_INT) {
            set_node(n, make_int(to_int(value)));
        } else {
            set_node(n, copy_value(value));
        }
        break;
    }
    case TGT_REF:
        store_into_ref(t->ref, value);
        break;
    default:
        break;
    }
}

static void drop_target(struct target *t)
{
    if (t->kind == TGT_REF)
        obj_drop(t->ref);
}

static struct obj *read_target(struct frame *f, struct target *t)
{
    switch (t->kind) {
    case TGT_LOCAL:
        return deref(f->locals[t->index]);
    case TGT_ARG:
        return deref(f->args[t->index]);
    case TGT_NODE:
        return read_named(f, t->node);
    case TGT_REF:
        return deref(t->ref);
    default:
        return make_int(0);
    }
}

static uint64_t eval_int(struct frame *f, const uint8_t **p, const uint8_t *end)
{
    struct obj *o = eval(f, p, end);
    uint64_t v = to_int(o);
    obj_drop(o);
    return v;
}

static struct obj *to_buffer(struct obj *o)
{
    if (!o)
        return make_bytes(T_BUF, 0, 0);
    if (o->type == T_BUF)
        return obj_hold(o);
    if (o->type == T_STR)
        return make_bytes(T_BUF, o->bytes, o->length + 1);
    uint64_t v = to_int(o);
    uint8_t bytes[8];
    for (int i = 0; i < 8; i++)
        bytes[i] = (uint8_t)(v >> (8 * i));
    return make_bytes(T_BUF, bytes, int_mask == 0xffffffffull ? 4 : 8);
}

static struct obj *to_string_hex(struct obj *o, bool decimal)
{
    char text[256];
    size_t used = 0;
    if (o && o->type == T_STR)
        return obj_hold(o);
    if (o && o->type == T_BUF) {
        for (uint32_t i = 0; i < o->length && used + 6 < sizeof(text); i++)
            used += (size_t)format(text + used, sizeof(text) - used, decimal ? "%s%u" : "%s0x%x", i ? "," : "",
                                   o->bytes[i]);
    } else {
        used = (size_t)format(text, sizeof(text), decimal ? "%u" : "%x", (unsigned)to_int(o));
    }
    return make_bytes(T_STR, (const uint8_t *)text, (uint32_t)used);
}

static int compare(struct obj *a, struct obj *b)
{
    if (a && b && (a->type == T_STR || a->type == T_BUF)) {
        struct obj *bb = b->type == T_STR || b->type == T_BUF ? obj_hold(b) : to_buffer(b);
        uint32_t n = a->length < bb->length ? a->length : bb->length;
        int c = memcmp(a->bytes, bb->bytes, n);
        if (!c)
            c = a->length < bb->length ? -1 : a->length > bb->length ? 1 : 0;
        obj_drop(bb);
        return c;
    }
    uint64_t x = to_int(a), y = to_int(b);
    return x < y ? -1 : x > y ? 1 : 0;
}

static void parse_field_list(struct frame *f, const uint8_t *p, const uint8_t *end, struct obj *templ)
{
    uint32_t bit = 0;
    uint8_t flags = templ->flags;
    while (p < end && !aml_error) {
        uint8_t c = *p;
        if (c == 0x00) {
            const uint8_t *dummy;
            uint32_t length = 0;
            p++;
            uint8_t lead = p[0];
            int extra = lead >> 6;
            length = extra ? lead & 0x0f : lead & 0x3f;
            for (int i = 0; i < extra; i++)
                length |= (uint32_t)p[1 + i] << (4 + 8 * i);
            p += 1 + extra;
            (void)dummy;
            bit += length;
        } else if (c == 0x01) {
            flags = (uint8_t)((flags & 0xf0) | (p[1] & 0x0f));
            p += 3;
        } else if (c == 0x02) {
            p++;
            if (*p == 0x11) {
                const uint8_t *e;
                pkg_length(p + 1, &e);
                p = e;
            } else {
                struct path path;
                p = parse_path(p, &path);
            }
        } else if (c == 0x03) {
            flags = (uint8_t)((flags & 0xf0) | (p[1] & 0x0f));
            p += 4;
        } else {
            char name[4];
            memcpy(name, p, 4);
            p += 4;
            uint8_t lead = p[0];
            int extra = lead >> 6;
            uint32_t length = extra ? lead & 0x0f : lead & 0x3f;
            for (int i = 0; i < extra; i++)
                length |= (uint32_t)p[1 + i] << (4 + 8 * i);
            p += 1 + extra;
            struct path path;
            memset(&path, 0, sizeof(path));
            path.count = 1;
            memcpy(path.segs[0], name, 4);
            struct node *n = create(f->scope, &path);
            struct obj *field = obj_new(T_FIELD);
            if (field) {
                field->kind = templ->kind;
                field->region = templ->region;
                field->index = templ->index;
                field->data = templ->data;
                field->bank = templ->bank;
                field->bank_value = templ->bank_value;
                field->flags = flags;
                field->bit_offset = bit;
                field->bit_length = length;
                set_node(n, field);
            }
            bit += length;
        }
    }
}

static struct obj *make_ref_node(struct node *n)
{
    struct obj *r = obj_new(T_REF);
    if (r) {
        r->ref_kind = REF_NODE;
        r->target_node = n;
    }
    return r;
}

static struct obj *eval_name(struct frame *f, const uint8_t **p, const uint8_t *end)
{
    struct path path;
    *p = parse_path(*p, &path);
    struct node *n = lookup(f->scope, &path);
    if (!n) {
        bad_opcode = 0x10000;
        missing_name[0] = path.count ? path.segs[path.count - 1][0] : '?';
        missing_name[1] = path.count ? path.segs[path.count - 1][1] : '?';
        missing_name[2] = path.count ? path.segs[path.count - 1][2] : '?';
        missing_name[3] = path.count ? path.segs[path.count - 1][3] : '?';
        aml_error = true;
        return make_int(0);
    }
    if (n->value && n->value->type == T_METHOD) {
        struct obj *args[7] = { 0 };
        int count = n->value->args;
        for (int i = 0; i < count; i++)
            args[i] = eval(f, p, end);
        struct obj *r = call_method(n, args, count, f->depth);
        for (int i = 0; i < count; i++)
            obj_drop(args[i]);
        return r;
    }
    if (n->value && (n->value->type == T_DEVICE || n->value->type == T_SCOPE || n->value->type == T_MUTEX ||
                     n->value->type == T_EVENT || n->value->type == T_REGION || n->value->type == T_POWER ||
                     n->value->type == T_PROCESSOR || n->value->type == T_THERMAL))
        return make_ref_node(n);
    return read_named(f, n);
}

static struct obj *binary(struct frame *f, const uint8_t **p, const uint8_t *end, uint8_t op)
{
    uint64_t a = eval_int(f, p, end);
    uint64_t b = eval_int(f, p, end);
    struct target t;
    *p = parse_target(f, *p, end, &t);
    uint64_t r = 0;
    switch (op) {
    case 0x72: r = a + b; break;
    case 0x74: r = a - b; break;
    case 0x77: r = a * b; break;
    case 0x79: r = b >= 64 ? 0 : a << b; break;
    case 0x7a: r = b >= 64 ? 0 : a >> b; break;
    case 0x7b: r = a & b; break;
    case 0x7c: r = ~(a & b); break;
    case 0x7d: r = a | b; break;
    case 0x7e: r = ~(a | b); break;
    case 0x7f: r = a ^ b; break;
    case 0x85: r = b ? a % b : 0; break;
    default: break;
    }
    struct obj *result = make_int(r);
    store(f, &t, result);
    drop_target(&t);
    return result;
}

static struct obj *eval(struct frame *f, const uint8_t **pp, const uint8_t *end)
{
    const uint8_t *p = *pp;
    if (p >= end || aml_error) {
        aml_error = true;
        return make_int(0);
    }
    if (budget && --budget == 0) {
        aml_error = true;
        return make_int(0);
    }
    uint8_t op = *p++;
    struct obj *result = 0;
    switch (op) {
    case 0x00: result = make_int(0); break;
    case 0x01: result = make_int(1); break;
    case 0xff: result = make_int(~0ull); break;
    case 0x0a: result = make_int(p[0]); p += 1; break;
    case 0x0b: result = make_int((uint64_t)p[0] | (uint64_t)p[1] << 8); p += 2; break;
    case 0x0c: result = make_int(rd32(p)); p += 4; break;
    case 0x0e: result = make_int(rd32(p) | (uint64_t)rd32(p + 4) << 32); p += 8; break;
    case 0x0d: {
        uint32_t n = 0;
        while (p + n < end && p[n])
            n++;
        result = make_bytes(T_STR, p, n);
        p += n + 1;
        break;
    }
    case 0x11: {
        const uint8_t *e;
        p = pkg_length(p, &e);
        uint64_t size = eval_int(f, &p, e);
        if (size > 65536)
            size = 65536;
        uint32_t init = (uint32_t)(e - p);
        result = make_bytes(T_BUF, 0, (uint32_t)(size > init ? size : init));
        if (result)
            memcpy(result->bytes, p, init);
        p = e;
        break;
    }
    case 0x12:
    case 0x13: {
        const uint8_t *e;
        p = pkg_length(p, &e);
        uint64_t count = op == 0x12 ? *p++ : eval_int(f, &p, e);
        if (count > 4096)
            count = 4096;
        result = make_pkg((uint32_t)count);
        for (uint32_t i = 0; p < e && result && !aml_error; i++) {
            struct obj *item;
            if (name_char(*p)) {
                struct path path;
                p = parse_path(p, &path);
                struct node *n = lookup(f->scope, &path);
                item = n && n->value && (n->value->type == T_INT || n->value->type == T_STR ||
                                         n->value->type == T_BUF || n->value->type == T_PKG)
                           ? obj_hold(n->value)
                           : make_ref_node(n);
            } else {
                item = eval(f, &p, e);
            }
            if (i < result->length) {
                obj_drop(result->items[i]);
                result->items[i] = item;
            } else {
                obj_drop(item);
            }
        }
        p = e;
        break;
    }
    case 0x06: {
        struct path a, b;
        p = parse_path(p, &a);
        p = parse_path(p, &b);
        struct node *source = lookup(f->scope, &a);
        struct node *alias = create(f->scope, &b);
        if (source && alias)
            set_node(alias, obj_hold(source->value));
        break;
    }
    case 0x08: {
        struct path path;
        p = parse_path(p, &path);
        struct obj *v = eval(f, &p, end);
        set_node(create(f->scope, &path), v);
        break;
    }
    case 0x10: {
        const uint8_t *e;
        p = pkg_length(p, &e);
        struct path path;
        p = parse_path(p, &path);
        struct node *n = lookup(f->scope, &path);
        if (!n && path.root && !path.count)
            n = &root_node;
        if (!n)
            n = create(f->scope, &path);
        if (n && !n->value)
            n->value = obj_new(T_SCOPE);
        struct node *saved = f->scope;
        if (n) {
            f->scope = n;
            exec_list(f, p, e);
            f->scope = saved;
        }
        p = e;
        break;
    }
    case 0x14: {
        const uint8_t *e;
        p = pkg_length(p, &e);
        struct path path;
        p = parse_path(p, &path);
        uint8_t flags = *p++;
        struct obj *m = obj_new(T_METHOD);
        if (m) {
            m->code = p;
            m->code_length = (uint32_t)(e - p);
            m->args = flags & 7;
        }
        set_node(create(f->scope, &path), m);
        p = e;
        break;
    }
    case 0x15: {
        struct path path;
        p = parse_path(p, &path);
        p += 2;
        break;
    }
    case 0x2e:
    case 0x2f:
    case 0x5c:
    case 0x5e:
    case 0x5f:
    case 'A' ... 'Z':
        p--;
        result = eval_name(f, &p, end);
        break;
    case 0x60 ... 0x67:
        result = deref(f->locals[op - 0x60]);
        break;
    case 0x68 ... 0x6e:
        result = deref(f->args[op - 0x68]);
        break;
    case 0x70: {
        struct obj *v = eval(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        store(f, &t, v);
        drop_target(&t);
        result = v;
        break;
    }
    case 0x71: {
        struct target t;
        p = parse_target(f, p, end, &t);
        if (t.kind == TGT_NODE) {
            result = make_ref_node(t.node);
        } else if (t.kind == TGT_LOCAL || t.kind == TGT_ARG) {
            result = obj_new(T_REF);
            if (result) {
                result->ref_kind = REF_ELEMENT;
                result->target = obj_hold(t.kind == TGT_LOCAL ? f->locals[t.index] : f->args[t.index]);
            }
        } else {
            result = t.kind == TGT_REF ? obj_hold(t.ref) : make_int(0);
        }
        drop_target(&t);
        break;
    }
    case 0x72: case 0x74: case 0x77: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e:
    case 0x7f: case 0x85:
        result = binary(f, &p, end, op);
        break;
    case 0x73: {
        struct obj *a = eval(f, &p, end);
        struct obj *b = eval(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        if (a && a->type == T_STR) {
            struct obj *bs = b && b->type == T_STR ? obj_hold(b) : to_string_hex(b, false);
            result = make_bytes(T_STR, 0, a->length + bs->length);
            if (result) {
                memcpy(result->bytes, a->bytes, a->length);
                memcpy(result->bytes + a->length, bs->bytes, bs->length);
            }
            obj_drop(bs);
        } else {
            struct obj *ab = to_buffer(a), *bb = to_buffer(b);
            result = make_bytes(T_BUF, 0, ab->length + bb->length);
            if (result) {
                memcpy(result->bytes, ab->bytes, ab->length);
                memcpy(result->bytes + ab->length, bb->bytes, bb->length);
            }
            obj_drop(ab);
            obj_drop(bb);
        }
        store(f, &t, result);
        drop_target(&t);
        obj_drop(a);
        obj_drop(b);
        break;
    }
    case 0x75:
    case 0x76: {
        struct target t;
        p = parse_target(f, p, end, &t);
        struct obj *v = read_target(f, &t);
        result = make_int(to_int(v) + (op == 0x75 ? 1 : (uint64_t)-1));
        obj_drop(v);
        store(f, &t, result);
        drop_target(&t);
        break;
    }
    case 0x78: {
        uint64_t a = eval_int(f, &p, end);
        uint64_t b = eval_int(f, &p, end);
        struct target rt, qt;
        p = parse_target(f, p, end, &rt);
        p = parse_target(f, p, end, &qt);
        struct obj *rem = make_int(b ? a % b : 0);
        result = make_int(b ? a / b : 0);
        store(f, &rt, rem);
        store(f, &qt, result);
        obj_drop(rem);
        drop_target(&rt);
        drop_target(&qt);
        break;
    }
    case 0x80: {
        uint64_t a = eval_int(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        result = make_int(~a);
        store(f, &t, result);
        drop_target(&t);
        break;
    }
    case 0x81:
    case 0x82: {
        uint64_t a = eval_int(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        uint64_t r = 0;
        if (a) {
            if (op == 0x81) {
                r = 64;
                while (!(a & (1ull << 63))) {
                    a <<= 1;
                    r--;
                }
            } else {
                r = 1;
                while (!(a & 1)) {
                    a >>= 1;
                    r++;
                }
            }
        }
        result = make_int(r);
        store(f, &t, result);
        drop_target(&t);
        break;
    }
    case 0x83: {
        struct obj *r = eval(f, &p, end);
        if (r && r->type == T_STR) {
            struct path path;
            memset(&path, 0, sizeof(path));
            result = make_int(0);
        } else {
            result = deref(r);
        }
        obj_drop(r);
        break;
    }
    case 0x86: {
        struct target t;
        p = parse_target(f, p, end, &t);
        eval_int(f, &p, end);
        drop_target(&t);
        break;
    }
    case 0x87: {
        struct target t;
        p = parse_target(f, p, end, &t);
        struct obj *v = read_target(f, &t);
        result = make_int(v && (v->type == T_STR || v->type == T_BUF || v->type == T_PKG) ? v->length : 0);
        obj_drop(v);
        drop_target(&t);
        break;
    }
    case 0x88: {
        struct obj *src = eval(f, &p, end);
        uint64_t index = eval_int(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        result = obj_new(T_REF);
        if (result) {
            result->ref_kind = REF_ELEMENT;
            result->target = src;
            result->integer = index;
        } else {
            obj_drop(src);
        }
        store(f, &t, result);
        drop_target(&t);
        break;
    }
    case 0x89: {
        struct obj *pkg = eval(f, &p, end);
        uint8_t op1 = *p++;
        struct obj *v1 = eval(f, &p, end);
        uint8_t op2 = *p++;
        struct obj *v2 = eval(f, &p, end);
        uint64_t start = eval_int(f, &p, end);
        uint64_t found = ~0ull;
        for (uint64_t i = start; pkg && pkg->type == T_PKG && i < pkg->length; i++) {
            struct obj *e = pkg->items[i];
            bool ok = true;
            uint8_t ops[2] = { op1, op2 };
            struct obj *vs[2] = { v1, v2 };
            for (int k = 0; k < 2; k++) {
                int c = compare(e, vs[k]);
                switch (ops[k]) {
                case 1: ok = ok && c == 0; break;
                case 2: ok = ok && c <= 0; break;
                case 3: ok = ok && c < 0; break;
                case 4: ok = ok && c >= 0; break;
                case 5: ok = ok && c > 0; break;
                default: break;
                }
            }
            if (ok) {
                found = i;
                break;
            }
        }
        result = make_int(found);
        obj_drop(pkg);
        obj_drop(v1);
        obj_drop(v2);
        break;
    }
    case 0x8a: case 0x8b: case 0x8c: case 0x8d: case 0x8f: {
        struct obj *buffer = eval(f, &p, end);
        uint64_t index = eval_int(f, &p, end);
        struct path path;
        p = parse_path(p, &path);
        struct obj *bf = obj_new(T_BUFFIELD);
        if (bf) {
            bf->target = buffer && buffer->type == T_REF ? deref(buffer) : obj_hold(buffer);
            uint32_t width = op == 0x8a ? 32 : op == 0x8b ? 16 : op == 0x8c ? 8 : op == 0x8d ? 1 : 64;
            bf->bit_offset = (uint32_t)(op == 0x8d ? index : index * 8);
            bf->bit_length = width;
        }
        obj_drop(buffer);
        set_node(create(f->scope, &path), bf);
        break;
    }
    case 0x8e: {
        struct target t;
        p = parse_target(f, p, end, &t);
        int type = 0;
        if (t.kind == TGT_NODE && t.node && t.node->value)
            type = t.node->value->type;
        else if (t.kind == TGT_LOCAL && f->locals[t.index])
            type = f->locals[t.index]->type;
        else if (t.kind == TGT_ARG && f->args[t.index])
            type = f->args[t.index]->type;
        if (type == T_SCOPE)
            type = 0;
        result = make_int((uint64_t)(type > 16 ? 0 : type));
        drop_target(&t);
        break;
    }
    case 0x90:
    case 0x91: {
        uint64_t a = eval_int(f, &p, end);
        uint64_t b = eval_int(f, &p, end);
        result = make_int(op == 0x90 ? (a && b ? ~0ull : 0) : (a || b ? ~0ull : 0));
        break;
    }
    case 0x92: {
        if (*p == 0x93 || *p == 0x94 || *p == 0x95) {
            uint8_t inner = *p++;
            struct obj *a = eval(f, &p, end);
            struct obj *b = eval(f, &p, end);
            int c = compare(a, b);
            bool r = inner == 0x93 ? c != 0 : inner == 0x94 ? c <= 0 : c >= 0;
            result = make_int(r ? ~0ull : 0);
            obj_drop(a);
            obj_drop(b);
        } else {
            result = make_int(eval_int(f, &p, end) ? 0 : ~0ull);
        }
        break;
    }
    case 0x93:
    case 0x94:
    case 0x95: {
        struct obj *a = eval(f, &p, end);
        struct obj *b = eval(f, &p, end);
        int c = compare(a, b);
        bool r = op == 0x93 ? c == 0 : op == 0x94 ? c > 0 : c < 0;
        result = make_int(r ? ~0ull : 0);
        obj_drop(a);
        obj_drop(b);
        break;
    }
    case 0x96:
    case 0x97:
    case 0x98:
    case 0x99: {
        struct obj *a = eval(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        if (op == 0x96)
            result = to_buffer(a);
        else if (op == 0x99)
            result = make_int(to_int(a));
        else
            result = to_string_hex(a, op == 0x97);
        store(f, &t, result);
        drop_target(&t);
        obj_drop(a);
        break;
    }
    case 0x9c: {
        struct obj *a = eval(f, &p, end);
        uint64_t limit = eval_int(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        struct obj *b = to_buffer(a);
        uint32_t n = 0;
        while (n < b->length && b->bytes[n] && n < limit)
            n++;
        result = make_bytes(T_STR, b->bytes, n);
        obj_drop(b);
        store(f, &t, result);
        drop_target(&t);
        obj_drop(a);
        break;
    }
    case 0x9d: {
        struct obj *v = eval(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        if (t.kind == TGT_NODE && t.node)
            set_node(t.node, copy_value(v));
        else
            store(f, &t, v);
        drop_target(&t);
        result = v;
        break;
    }
    case 0x9e: {
        struct obj *src = eval(f, &p, end);
        uint64_t index = eval_int(f, &p, end);
        uint64_t length = eval_int(f, &p, end);
        struct target t;
        p = parse_target(f, p, end, &t);
        uint32_t total = src && (src->type == T_STR || src->type == T_BUF) ? src->length : 0;
        if (index > total)
            index = total;
        if (index + length > total)
            length = total - index;
        result = make_bytes(src && src->type == T_STR ? T_STR : T_BUF, src ? src->bytes + index : 0,
                            (uint32_t)length);
        store(f, &t, result);
        drop_target(&t);
        obj_drop(src);
        break;
    }
    case 0x9f:
        f->flow = FLOW_CONTINUE;
        break;
    case 0xa0: {
        const uint8_t *e;
        p = pkg_length(p, &e);
        uint64_t predicate = eval_int(f, &p, e);
        if (predicate)
            exec_list(f, p, e);
        p = e;
        if (p < end && *p == 0xa1) {
            const uint8_t *else_end;
            const uint8_t *body = pkg_length(p + 1, &else_end);
            if (!predicate && f->flow == FLOW_NONE)
                exec_list(f, body, else_end);
            p = else_end;
        }
        break;
    }
    case 0xa1: {
        const uint8_t *e;
        pkg_length(p, &e);
        p = e;
        break;
    }
    case 0xa2: {
        const uint8_t *e;
        const uint8_t *start = pkg_length(p, &e);
        for (int guard = 0; guard < 100000 && !aml_error; guard++) {
            const uint8_t *q = start;
            if (!eval_int(f, &q, e))
                break;
            exec_list(f, q, e);
            if (f->flow == FLOW_BREAK) {
                f->flow = FLOW_NONE;
                break;
            }
            if (f->flow == FLOW_CONTINUE)
                f->flow = FLOW_NONE;
            if (f->flow == FLOW_RETURN)
                break;
        }
        p = e;
        break;
    }
    case 0xa3:
    case 0xcc:
        break;
    case 0xa4: {
        struct obj *v = eval(f, &p, end);
        obj_drop(f->result);
        f->result = v && v->type == T_REF ? deref(v) : obj_hold(v);
        obj_drop(v);
        f->flow = FLOW_RETURN;
        break;
    }
    case 0xa5:
        f->flow = FLOW_BREAK;
        break;
    case 0x5b: {
        uint8_t ext = *p++;
        switch (ext) {
        case 0x01: {
            struct path path;
            p = parse_path(p, &path);
            p++;
            set_node(create(f->scope, &path), obj_new(T_MUTEX));
            break;
        }
        case 0x02: {
            struct path path;
            p = parse_path(p, &path);
            set_node(create(f->scope, &path), obj_new(T_EVENT));
            break;
        }
        case 0x12: {
            struct path path;
            const uint8_t *q = p;
            bool exists = false;
            struct node *n = 0;
            if (name_char(*q)) {
                p = parse_path(q, &path);
                n = lookup(f->scope, &path);
                exists = n != 0;
            } else {
                struct target src;
                p = parse_target(f, p, end, &src);
                exists = src.kind == TGT_LOCAL || src.kind == TGT_ARG;
                drop_target(&src);
            }
            struct target t;
            p = parse_target(f, p, end, &t);
            if (exists && n) {
                struct obj *ref = make_ref_node(n);
                store(f, &t, ref);
                obj_drop(ref);
            }
            drop_target(&t);
            result = make_int(exists ? ~0ull : 0);
            break;
        }
        case 0x13: {
            struct obj *buffer = eval(f, &p, end);
            uint64_t index = eval_int(f, &p, end);
            uint64_t bits = eval_int(f, &p, end);
            struct path path;
            p = parse_path(p, &path);
            struct obj *bf = obj_new(T_BUFFIELD);
            if (bf) {
                bf->target = buffer && buffer->type == T_REF ? deref(buffer) : obj_hold(buffer);
                bf->bit_offset = (uint32_t)index;
                bf->bit_length = (uint32_t)bits;
            }
            obj_drop(buffer);
            set_node(create(f->scope, &path), bf);
            break;
        }
        case 0x1f:
            for (int i = 0; i < 6; i++)
                obj_drop(eval(f, &p, end));
            result = make_int(0);
            break;
        case 0x20: {
            struct target a, b;
            p = parse_target(f, p, end, &a);
            p = parse_target(f, p, end, &b);
            drop_target(&a);
            drop_target(&b);
            break;
        }
        case 0x21:
            stall(eval_int(f, &p, end) & 0xff);
            break;
        case 0x22: {
            uint64_t ms = eval_int(f, &p, end);
            uint64_t cap = polling ? 1 : 20;
            stall((ms > cap ? cap : ms) * 1000);
            break;
        }
        case 0x23: {
            struct target t;
            p = parse_target(f, p, end, &t);
            p += 2;
            drop_target(&t);
            result = make_int(0);
            break;
        }
        case 0x24:
        case 0x26:
        case 0x27: {
            struct target t;
            p = parse_target(f, p, end, &t);
            drop_target(&t);
            break;
        }
        case 0x25: {
            struct target t;
            p = parse_target(f, p, end, &t);
            eval_int(f, &p, end);
            drop_target(&t);
            result = make_int(0);
            break;
        }
        case 0x28:
        case 0x29: {
            uint64_t v = eval_int(f, &p, end);
            struct target t;
            p = parse_target(f, p, end, &t);
            uint64_t r = 0;
            if (ext == 0x28) {
                uint64_t scale = 1;
                for (int i = 0; i < 16; i++, v >>= 4, scale *= 10)
                    r += (v & 15) * scale;
            } else {
                for (int i = 0; i < 16 && v; i++, v /= 10)
                    r |= (v % 10) << (4 * i);
            }
            result = make_int(r);
            store(f, &t, result);
            drop_target(&t);
            break;
        }
        case 0x30:
            result = make_int(2);
            break;
        case 0x31:
            result = make_int(0);
            break;
        case 0x32:
            p += 5;
            eval_int(f, &p, end);
            aml_error = true;
            break;
        case 0x33:
            result = make_int(timer_ticks() * 10000);
            break;
        case 0x80: {
            struct path path;
            p = parse_path(p, &path);
            uint8_t space = *p++;
            uint64_t offset = eval_int(f, &p, end);
            uint64_t length = eval_int(f, &p, end);
            struct node *n = create(f->scope, &path);
            struct obj *r = obj_new(T_REGION);
            if (r) {
                r->space = space;
                r->offset = offset;
                r->region_length = length;
                r->owner = n;
                if (n && n->value && n->value->type == T_REGION && n->value->offset == offset &&
                    n->value->region_length == length) {
                    obj_drop(r);
                    break;
                }
            }
            set_node(n, r);
            break;
        }
        case 0x81:
        case 0x86:
        case 0x87: {
            const uint8_t *e;
            p = pkg_length(p, &e);
            struct obj templ;
            memset(&templ, 0, sizeof(templ));
            struct path a, b;
            p = parse_path(p, &a);
            if (ext == 0x81) {
                templ.kind = FIELD_NORMAL;
                templ.region = lookup(f->scope, &a);
            } else if (ext == 0x86) {
                p = parse_path(p, &b);
                templ.kind = FIELD_INDEX;
                templ.index = lookup(f->scope, &a);
                templ.data = lookup(f->scope, &b);
            } else {
                p = parse_path(p, &b);
                templ.kind = FIELD_BANK;
                templ.region = lookup(f->scope, &a);
                templ.bank = lookup(f->scope, &b);
                templ.bank_value = eval_int(f, &p, e);
            }
            templ.flags = *p++;
            parse_field_list(f, p, e, &templ);
            p = e;
            break;
        }
        case 0x82:
        case 0x83:
        case 0x84:
        case 0x85: {
            const uint8_t *e;
            p = pkg_length(p, &e);
            struct path path;
            p = parse_path(p, &path);
            if (ext == 0x83)
                p += 6;
            else if (ext == 0x84)
                p += 3;
            struct node *n = create(f->scope, &path);
            int type = ext == 0x82 ? T_DEVICE : ext == 0x83 ? T_PROCESSOR : ext == 0x84 ? T_POWER : T_THERMAL;
            if (n && (!n->value || n->value->type == T_SCOPE))
                set_node(n, obj_new(type));
            struct node *saved = f->scope;
            if (n) {
                f->scope = n;
                exec_list(f, p, e);
                f->scope = saved;
            }
            p = e;
            break;
        }
        case 0x88: {
            struct path path;
            p = parse_path(p, &path);
            for (int i = 0; i < 3; i++)
                obj_drop(eval(f, &p, end));
            set_node(create(f->scope, &path), obj_new(T_REGION));
            break;
        }
        default:
            bad_opcode = 0x5b00 | ext;
            aml_error = true;
            break;
        }
        break;
    }
    default:
        bad_opcode = op;
        aml_error = true;
        break;
    }
    *pp = p;
    return result;
}

static void exec_list(struct frame *f, const uint8_t *p, const uint8_t *end)
{
    while (p < end && f->flow == FLOW_NONE && !aml_error) {
        struct obj *r = eval(f, &p, end);
        obj_drop(r);
    }
}

static void load_table(const uint8_t *table)
{
    uint32_t length = rd32(table + 4);
    if (length <= 36)
        return;
    struct frame f;
    memset(&f, 0, sizeof(f));
    f.scope = &root_node;
    aml_error = false;
    budget = 0;
    exec_list(&f, table + 36, table + length);
    if (aml_error)
        kprintf("acpi: stopped reading %c%c%c%c early, some devices may be missing\n", table[0], table[1], table[2],
                table[3]);
    aml_error = false;
    for (int i = 0; i < 8; i++)
        obj_drop(f.locals[i]);
}

static void add_builtin(const char *name, struct obj *value)
{
    struct node *n = kzalloc(sizeof(struct node));
    if (!n)
        return;
    memcpy(n->name, name, 4);
    n->parent = &root_node;
    n->next = root_node.child;
    root_node.child = n;
    n->value = value;
}

static struct obj *run(struct node *n, struct obj **args, int count)
{
    aml_error = false;
    budget = polling ? 20000 : 200000;
    struct obj *r = call_method(n, args, count, 0);
    bool failed = aml_error;
    aml_error = false;
    budget = 0;
    if (failed) {
        obj_drop(r);
        return 0;
    }
    return r;
}

static struct obj *evaluate(struct node *device, const char *name)
{
    struct node *n = device ? child_named(device, name) : 0;
    if (!n || !n->value)
        return 0;
    if (n->value->type == T_METHOD)
        return run(n, 0, 0);
    return read_named(0, n);
}

static uint32_t eisa_id(const char *text)
{
    uint32_t c1 = (uint32_t)(text[0] - 0x40), c2 = (uint32_t)(text[1] - 0x40), c3 = (uint32_t)(text[2] - 0x40);
    uint32_t hex = 0;
    for (int i = 3; i < 7; i++)
        hex = hex << 4 | (uint32_t)(text[i] <= '9' ? text[i] - '0' : text[i] - 'A' + 10);
    uint32_t id = c1 << 26 | c2 << 21 | c3 << 16 | hex;
    return (id >> 24 & 0xff) | (id >> 8 & 0xff00) | (id << 8 & 0xff0000) | (id << 24 & 0xff000000u);
}

static bool has_id(struct node *device, const char *id)
{
    const char *names[2] = { "_HID", "_CID" };
    bool match = false;
    for (int k = 0; k < 2 && !match; k++) {
        struct obj *v = evaluate(device, names[k]);
        if (!v)
            continue;
        if (v->type == T_INT)
            match = (uint32_t)v->integer == eisa_id(id);
        else if (v->type == T_STR)
            match = !strcmp((const char *)v->bytes, id);
        else if (v->type == T_PKG)
            for (uint32_t i = 0; i < v->length && !match; i++) {
                struct obj *e = v->items[i];
                match = (e->type == T_INT && (uint32_t)e->integer == eisa_id(id)) ||
                        (e->type == T_STR && !strcmp((const char *)e->bytes, id));
            }
        obj_drop(v);
    }
    return match;
}

static uint64_t device_status(struct node *device)
{
    struct obj *v = evaluate(device, "_STA");
    if (!v)
        return 0x0f;
    uint64_t s = to_int(v);
    obj_drop(v);
    return s;
}

static void scan_devices(struct node *n, int depth)
{
    if (depth > 12)
        return;
    for (struct node *c = n->child; c; c = c->next) {
        if (c->value && c->value->type == T_DEVICE) {
            if (!ec_node && has_id(c, "PNP0C09"))
                ec_node = c;
            else if (!lid_node && has_id(c, "PNP0C0D"))
                lid_node = c;
            else if (battery_count < 4 && has_id(c, "PNP0C0A"))
                battery_nodes[battery_count++] = c;
            else if (!adapter_node && has_id(c, "ACPI0003"))
                adapter_node = c;
        }
        scan_devices(c, depth + 1);
    }
}

static void ec_ports_from_crs(void)
{
    struct obj *crs = evaluate(ec_node, "_CRS");
    if (!crs || crs->type != T_BUF) {
        obj_drop(crs);
        return;
    }
    uint16_t ports[2];
    int found = 0;
    for (uint32_t i = 0; i < crs->length && found < 2;) {
        uint8_t tag = crs->bytes[i];
        if (tag & 0x80) {
            if (i + 3 > crs->length)
                break;
            i += 3u + (uint32_t)(crs->bytes[i + 1] | crs->bytes[i + 2] << 8);
            continue;
        }
        uint32_t size = tag & 7;
        if ((tag >> 3) == 0x08 && i + 8 <= crs->length)
            ports[found++] = (uint16_t)(crs->bytes[i + 2] | crs->bytes[i + 3] << 8);
        else if ((tag >> 3) == 0x09 && i + 4 <= crs->length)
            ports[found++] = (uint16_t)(crs->bytes[i + 1] | (crs->bytes[i + 2] & 3) << 8);
        if ((tag >> 3) == 0x0f)
            break;
        i += 1 + size;
    }
    if (found == 2) {
        ec_data = ports[0];
        ec_command = ports[1];
    }
    obj_drop(crs);
}

static void explain(const char *what, struct obj *value)
{
    if (polling)
        return;
    if (value) {
        kprintf("acpi: %s gave %s\n", what,
                value->type == T_PKG ? "a package" : value->type == T_INT ? "a number" : "something else");
        return;
    }
    if (bad_opcode >= 0x10000)
        kprintf("acpi: %s failed, it uses %s which is not defined\n", what, missing_name);
    else
        kprintf("acpi: %s failed at aml opcode %x\n", what, (unsigned)bad_opcode);
    bad_opcode = -1;
}

static bool battery_reading(struct node *battery)
{
    struct obj *info = child_named(battery, "_BIX") ? evaluate(battery, "_BIX") : 0;
    uint32_t full_index = 3;
    if (child_named(battery, "_BIX"))
        explain("battery _BIX", info);
    if (!info || info->type != T_PKG) {
        obj_drop(info);
        info = evaluate(battery, "_BIF");
        full_index = 2;
        explain("battery _BIF", info);
    }
    struct obj *state = evaluate(battery, "_BST");
    explain("battery _BST", state);
    bool found = false;
    if (info && info->type == T_PKG && state && state->type == T_PKG && state->length >= 3 &&
        info->length > full_index) {
        uint64_t full = to_int(info->items[full_index]);
        if (!full || full == 0xffffffffu)
            full = to_int(info->items[full_index - 1]);
        uint64_t remaining = to_int(state->items[2]);
        uint64_t flags = to_int(state->items[0]);
        if (!polling)
            kprintf("acpi: battery full %u, left %u, flags %x\n", (unsigned)full, (unsigned)remaining,
                    (unsigned)flags);
        if (full && full != 0xffffffffu && remaining != 0xffffffffu && remaining <= full + full / 4) {
            uint64_t percent = remaining * 100 / full;
            status.battery_present = 1;
            status.battery_percent = (uint8_t)(percent > 100 ? 100 : percent);
            status.charging = (flags & 2) ? 1 : 0;
            found = true;
        }
    }
    obj_drop(info);
    obj_drop(state);
    return found;
}

static void read_battery(void)
{
    status.battery_present = 0;
    uint64_t sta[4];
    for (int i = 0; i < battery_count; i++) {
        struct node *b = battery_nodes[i];
        sta[i] = device_status(b);
        if (!polling)
            kprintf("acpi: battery %c%c%c%c status %x\n", b->name[0], b->name[1], b->name[2], b->name[3],
                    (unsigned)sta[i]);
    }
    for (int i = 0; i < battery_count; i++)
        if ((sta[i] & 0x10) && battery_reading(battery_nodes[i]))
            return;
    for (int i = 0; i < battery_count; i++)
        if (!(sta[i] & 0x10) && battery_reading(battery_nodes[i]))
            return;
}

static void read_lid(void)
{
    if (!lid_node)
        return;
    struct obj *v = evaluate(lid_node, "_LID");
    explain("lid _LID", v);
    if (!v && polling)
        poll_failures++;
    if (v) {
        status.lid_present = 1;
        status.lid_open = to_int(v) ? 1 : 0;
        obj_drop(v);
    }
}

static void read_adapter(void)
{
    if (!adapter_node)
        return;
    struct obj *v = evaluate(adapter_node, "_PSR");
    if (v) {
        status.ac_present = 1;
        status.ac_online = to_int(v) ? 1 : 0;
        obj_drop(v);
    }
}

static void handle_ec_events(void)
{
    if (!ec_node || ec_failures > 8)
        return;
    uint8_t s = inb(ec_command);
    if (s == 0xff || !(s & 0x20))
        return;
    if (!ec_wait(2, false))
        return;
    outb(ec_command, 0x84);
    if (!ec_wait(1, true))
        return;
    uint8_t query = inb(ec_data);
    if (!query)
        return;
    static const char hex[] = "0123456789ABCDEF";
    char name[4] = { '_', 'Q', hex[query >> 4], hex[query & 15] };
    struct node *method = child_named(ec_node, name);
    if (method) {
        struct obj *r = run(method, 0, 0);
        if (!r)
            poll_failures++;
        obj_drop(r);
    }
}

void aml_init(const uint8_t *dsdt, const uint8_t *const *ssdts, int ssdt_count, const uint8_t *ecdt)
{
    if (!dsdt)
        return;
    if (dsdt[8] < 2)
        int_mask = 0xffffffffull;
    struct obj *osi = obj_new(T_METHOD);
    if (osi) {
        osi->args = 1;
        osi->native = call_native_osi;
    }
    add_builtin("_OSI", osi);
    add_builtin("_OS_", make_bytes(T_STR, (const uint8_t *)"Microsoft Windows NT", 20));
    add_builtin("_REV", make_int(2));
    add_builtin("_GL_", obj_new(T_MUTEX));
    static const char *const scopes[] = { "_SB_", "_GPE", "_PR_", "_TZ_", "_SI_" };
    for (int i = 0; i < 5; i++)
        add_builtin(scopes[i], obj_new(T_SCOPE));
    load_table(dsdt);
    for (int i = 0; i < ssdt_count; i++)
        load_table(ssdts[i]);
    if (ecdt && rd32(ecdt + 4) >= 76) {
        ec_command = (uint16_t)rd32(ecdt + 40);
        ec_data = (uint16_t)rd32(ecdt + 52);
    }
    scan_devices(&root_node, 0);
    if (ec_node) {
        if (!ecdt)
            ec_ports_from_crs();
        struct node *reg = child_named(ec_node, "_REG");
        if (reg) {
            struct obj *args[2] = { make_int(3), make_int(1) };
            obj_drop(run(reg, args, 2));
            obj_drop(args[0]);
            obj_drop(args[1]);
        }
    }
    aml_ready = true;
    read_lid();
    read_battery();
    read_adapter();
    kprintf("acpi: aml loaded. ec %s at %x/%x, lid %s, battery %s, charger %s\n", ec_node ? "found" : "missing",
            ec_data, ec_command, lid_node ? (status.lid_open ? "open" : "closed") : "missing",
            status.battery_present ? "found" : "missing", adapter_node ? "found" : "missing");
}

void aml_poll(void)
{
    if (!aml_ready || poll_failures > 20)
        return;
    static uint64_t last_event, last_lid, last_battery;
    uint64_t now = timer_ticks();
    polling = true;
    if (now - last_event >= 100) {
        last_event = now;
        handle_ec_events();
    }
    if (now - last_lid >= 1000) {
        last_lid = now;
        bool had = status.lid_present;
        read_lid();
        if (lid_node && !status.lid_present && had)
            poll_failures++;
    }
    if (now - last_battery >= 30000) {
        last_battery = now;
        read_battery();
        read_adapter();
    }
    polling = false;
    if (poll_failures > 20)
        kprintf("acpi: firmware code kept failing, stopped watching the lid and battery\n");
}

static struct node *find_with(struct node *n, const char *name, int depth)
{
    if (depth > 14)
        return 0;
    for (struct node *c = n->child; c; c = c->next) {
        if (child_named(c, name) && c->value && c->value->type == T_DEVICE)
            return c;
        struct node *found = find_with(c, name, depth + 1);
        if (found)
            return found;
    }
    return 0;
}

void aml_backlight(bool on)
{
    static struct node *panel;
    static bool searched;
    static uint64_t saved_level;
    static bool have_saved;
    if (!aml_ready)
        return;
    if (!searched) {
        searched = true;
        panel = find_with(&root_node, "_BCM", 0);
    }
    if (!panel)
        return;
    struct node *bcm = child_named(panel, "_BCM");
    if (!on) {
        struct obj *current = evaluate(panel, "_BQC");
        if (current) {
            saved_level = to_int(current);
            have_saved = true;
        }
        obj_drop(current);
        uint64_t lowest = 0;
        struct obj *levels = evaluate(panel, "_BCL");
        if (levels && levels->type == T_PKG && levels->length > 2) {
            lowest = to_int(levels->items[2]);
            for (uint32_t i = 2; i < levels->length; i++)
                if (to_int(levels->items[i]) < lowest)
                    lowest = to_int(levels->items[i]);
            if (!have_saved) {
                saved_level = to_int(levels->items[0]);
                have_saved = true;
            }
        }
        obj_drop(levels);
        struct obj *arg = make_int(lowest);
        obj_drop(run(bcm, &arg, 1));
        obj_drop(arg);
    } else if (have_saved) {
        struct obj *arg = make_int(saved_level);
        obj_drop(run(bcm, &arg, 1));
        obj_drop(arg);
    }
}

void aml_status(struct flint_power_status *out)
{
    *out = status;
}
