#include <bearssl.h>

#include "accounts.h"

#define HASH_ROUNDS 2000
#define FILE_MAX 8192

static const char hex_digits[] = "0123456789abcdef";

bool accounts_persistent(void)
{
    struct flint_sysinfo info;
    sysinfo(&info);
    return info.disk_mounted;
}

static const char *accounts_path(void)
{
    return accounts_persistent() ? "disk/accounts.cfg" : "accounts.cfg";
}

static const char *settings_path(void)
{
    return accounts_persistent() ? "disk/settings.cfg" : "settings.cfg";
}

static long read_file(const char *path, char *buffer, size_t size)
{
    uint32_t saved = become_system();
    int fd = open(path, 0);
    return_from_system(saved);
    if (fd < 0)
        return -1;
    long total = 0;
    long count;
    while (total + 1 < (long)size && (count = read(fd, buffer + total, size - 1 - (size_t)total)) > 0)
        total += count;
    close(fd);
    buffer[total] = 0;
    return total;
}

static bool write_file(const char *path, const char *text, size_t length)
{
    uint32_t saved = become_system();
    int fd = open(path, FLINT_O_CREATE);
    bool ok = fd >= 0 && write(fd, text, length) == (long)length;
    if (fd >= 0)
        close(fd);
    return_from_system(saved);
    return ok;
}

static void to_hex(const uint8_t *bytes, size_t count, char *out)
{
    for (size_t i = 0; i < count; i++) {
        out[i * 2] = hex_digits[bytes[i] >> 4];
        out[i * 2 + 1] = hex_digits[bytes[i] & 15];
    }
    out[count * 2] = 0;
}

static int hex_value(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool from_hex(const char *text, size_t length, uint8_t *out, size_t count)
{
    if (length != count * 2)
        return false;
    for (size_t i = 0; i < count; i++) {
        int high = hex_value(text[i * 2]);
        int low = hex_value(text[i * 2 + 1]);
        if (high < 0 || low < 0)
            return false;
        out[i] = (uint8_t)(high << 4 | low);
    }
    return true;
}

static char *next_field(char **cursor, char separator)
{
    char *start = *cursor;
    while (**cursor && **cursor != separator && **cursor != '\n')
        (*cursor)++;
    if (**cursor == separator)
        *(*cursor)++ = 0;
    return start;
}

static bool parse_account(char *line, struct account *account)
{
    char *cursor = line;
    char *name = next_field(&cursor, '\t');
    char *salt = next_field(&cursor, '\t');
    char *hash = next_field(&cursor, '\t');
    char *photo = next_field(&cursor, '\t');
    char *uid = next_field(&cursor, '\t');
    char *email = next_field(&cursor, '\t');
    if (!name[0])
        return false;
    memset(account, 0, sizeof(*account));
    str_copy(account->name, name, sizeof(account->name));
    str_copy(account->photo, photo, sizeof(account->photo));
    str_copy(account->email, email, sizeof(account->email));
    for (const char *c = uid; *c >= '0' && *c <= '9'; c++)
        account->uid = account->uid * 10 + (uint32_t)(*c - '0');
    return from_hex(salt, strlen(salt), account->salt, sizeof(account->salt)) &&
           from_hex(hash, strlen(hash), account->hash, sizeof(account->hash));
}

int accounts_load(struct account *list, int max)
{
    static char text[FILE_MAX];
    if (read_file(accounts_path(), text, sizeof(text)) < 0)
        return 0;
    int count = 0;
    char *cursor = text;
    while (*cursor && count < max) {
        char *line = cursor;
        while (*cursor && *cursor != '\n')
            cursor++;
        if (*cursor)
            *cursor++ = 0;
        if (parse_account(line, &list[count]))
            count++;
    }
    for (int i = 0; i < count; i++) {
        if (list[i].uid)
            continue;
        uint32_t next = 1000;
        for (int j = 0; j < count; j++)
            if (list[j].uid >= next)
                next = list[j].uid + 1;
        list[i].uid = next;
    }
    return count;
}

bool account_admin(const struct account *account)
{
    return account && account->email[0] && vinbid_staff(account->email);
}

bool accounts_save(const struct account *list, int count)
{
    static char text[FILE_MAX];
    size_t used = 0;
    for (int i = 0; i < count && used + 256 < sizeof(text); i++) {
        char salt[33], hash[65];
        to_hex(list[i].salt, sizeof(list[i].salt), salt);
        to_hex(list[i].hash, sizeof(list[i].hash), hash);
        used += (size_t)format(text + used, sizeof(text) - used, "%s\t%s\t%s\t%s\t%u\t%s\n", list[i].name, salt,
                               hash, list[i].photo, list[i].uid, list[i].email);
    }
    return write_file(accounts_path(), text, used);
}

static void derive(const uint8_t salt[16], const char *password, uint8_t out[32])
{
    br_sha256_context context;
    br_sha256_init(&context);
    br_sha256_update(&context, salt, 16);
    br_sha256_update(&context, password, strlen(password));
    br_sha256_out(&context, out);
    for (int round = 1; round < HASH_ROUNDS; round++) {
        br_sha256_init(&context);
        br_sha256_update(&context, out, 32);
        br_sha256_update(&context, salt, 16);
        br_sha256_out(&context, out);
    }
}

void account_set_password(struct account *account, const char *password)
{
    random_bytes(account->salt, sizeof(account->salt));
    derive(account->salt, password, account->hash);
}

bool account_check(const struct account *account, const char *password)
{
    uint8_t hash[32];
    derive(account->salt, password, hash);
    uint8_t difference = 0;
    for (int i = 0; i < 32; i++)
        difference |= (uint8_t)(hash[i] ^ account->hash[i]);
    return !difference;
}

void setting_load(const char *key, char *value, size_t size)
{
    static char text[FILE_MAX];
    value[0] = 0;
    if (read_file(settings_path(), text, sizeof(text)) < 0)
        return;
    size_t key_length = strlen(key);
    for (char *line = text; *line;) {
        char *end = line;
        while (*end && *end != '\n')
            end++;
        if (!strncmp(line, key, key_length) && line[key_length] == '\t') {
            char saved = *end;
            *end = 0;
            str_copy(value, line + key_length + 1, size);
            *end = saved;
            return;
        }
        line = *end ? end + 1 : end;
    }
}

void setting_save(const char *key, const char *value)
{
    static char text[FILE_MAX];
    static char output[FILE_MAX];
    if (read_file(settings_path(), text, sizeof(text)) < 0)
        text[0] = 0;
    size_t used = 0;
    size_t key_length = strlen(key);
    for (char *line = text; *line;) {
        char *end = line;
        while (*end && *end != '\n')
            end++;
        bool same = !strncmp(line, key, key_length) && line[key_length] == '\t';
        if (!same && end > line && used + (size_t)(end - line) + 2 < sizeof(output)) {
            memcpy(output + used, line, (size_t)(end - line));
            used += (size_t)(end - line);
            output[used++] = '\n';
        }
        line = *end ? end + 1 : end;
    }
    used += (size_t)format(output + used, sizeof(output) - used, "%s\t%s\n", key, value);
    write_file(settings_path(), output, used);
}
