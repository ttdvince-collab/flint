#pragma once

#include <stdint.h>

void shell_execute(const char *input);
void shell_set_user_names(const char *(*lookup)(uint32_t uid));
