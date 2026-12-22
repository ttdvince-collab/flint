#pragma once

#include "flint.h"

#define ACCOUNTS_MAX 8
#define ACCOUNT_NAME_MAX 32
#define SETTING_MAX 64
#define ACCOUNT_EMAIL_MAX 96

struct account {
    char name[ACCOUNT_NAME_MAX];
    uint8_t salt[16];
    uint8_t hash[32];
    char photo[FLINT_NAME_MAX];
    uint32_t uid;
    char email[ACCOUNT_EMAIL_MAX];
};

int accounts_load(struct account *list, int max);
bool accounts_save(const struct account *list, int count);
void account_set_password(struct account *account, const char *password);
bool account_check(const struct account *account, const char *password);
bool accounts_persistent(void);
bool account_admin(const struct account *account);
bool vinbid_staff(const char *email);
void setting_load(const char *key, char *value, size_t size);
void setting_save(const char *key, const char *value);
