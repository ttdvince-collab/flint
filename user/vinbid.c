#include "desktop.h"
#include "http.h"

#define VINBID_LOGIN "https://vinbid.store/api/app-login"
#define STAFF_DOMAIN "@vinbid.store"

static size_t json_escape(char *out, size_t size, size_t used, const char *text)
{
    for (const char *c = text; *c && used + 7 < size; c++) {
        unsigned char ch = (unsigned char)*c;
        if (ch == '"' || ch == '\\') {
            out[used++] = '\\';
            out[used++] = (char)ch;
        } else if (ch < 0x20) {
            used += (size_t)format(out + used, size - used, "\\u%04x", ch);
        } else {
            out[used++] = (char)ch;
        }
    }
    out[used] = 0;
    return used;
}

static size_t json_append(char *out, size_t size, size_t used, const char *text)
{
    for (const char *c = text; *c && used + 1 < size; c++)
        out[used++] = *c;
    out[used] = 0;
    return used;
}

static const char *json_find(const char *body, const char *key)
{
    char needle[40];
    format(needle, sizeof(needle), "\"%s\"", key);
    size_t length = strlen(needle);
    for (const char *p = body; *p; p++) {
        if (strncmp(p, needle, length))
            continue;
        p += length;
        while (*p == ' ' || *p == ':')
            p++;
        return p;
    }
    return 0;
}

static bool json_true(const char *body, const char *key)
{
    const char *value = json_find(body, key);
    return value && !strncmp(value, "true", 4);
}

static void json_text(const char *body, const char *key, char *out, size_t size)
{
    out[0] = 0;
    const char *value = json_find(body, key);
    if (!value || *value != '"')
        return;
    size_t used = 0;
    for (value++; *value && *value != '"' && used + 1 < size; value++) {
        if (*value == '\\' && value[1]) {
            value++;
            if (*value == 'u') {
                value += 4;
                out[used++] = '?';
                continue;
            }
        }
        out[used++] = *value;
    }
    out[used] = 0;
}

bool vinbid_staff(const char *email)
{
    size_t length = strlen(email), suffix = strlen(STAFF_DOMAIN);
    if (length <= suffix)
        return false;
    const char *tail = email + length - suffix;
    for (size_t i = 0; i < suffix; i++) {
        char c = tail[i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if (c != STAFF_DOMAIN[i])
            return false;
    }
    return true;
}

enum vinbid_result vinbid_sign_in(const char *email, const char *password, const char *code, char *name,
                                  size_t name_size, char *error, size_t error_size)
{
    static char body[1024];
    size_t used = json_append(body, sizeof(body), 0, "{\"email\":\"");
    used = json_escape(body, sizeof(body), used, email);
    used = json_append(body, sizeof(body), used, "\",\"password\":\"");
    used = json_escape(body, sizeof(body), used, password);
    used = json_append(body, sizeof(body), used, "\",\"code\":\"");
    used = json_escape(body, sizeof(body), used, code);
    json_append(body, sizeof(body), used, "\"}");
    name[0] = 0;
    struct http_result result;
    if (!http_post_json(VINBID_LOGIN, body, &result)) {
        format(error, error_size, "Could not reach vinbid: %s", result.error);
        http_result_free(&result);
        return VINBID_FAILED;
    }
    enum vinbid_result answer = VINBID_FAILED;
    const char *reply = result.body ? result.body : "";
    if (json_true(reply, "ok")) {
        json_text(reply, "name", name, name_size);
        error[0] = 0;
        answer = VINBID_OK;
    } else {
        json_text(reply, "error", error, error_size);
        if (!error[0])
            format(error, error_size, "vinbid answered with status %d", result.status);
        if (json_true(reply, "need2fa"))
            answer = VINBID_NEED_CODE;
    }
    http_result_free(&result);
    return answer;
}
