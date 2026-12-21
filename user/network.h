#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui.h"

int network_panel_height(void);
void network_panel_draw(struct surface *s, int x, int y, int width, bool dark);
bool network_panel_click(int x, int y, int width);
bool network_panel_key(int key);
bool network_panel_focused(void);
