#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui.h"

void network_panel_draw(struct surface *s, int x, int y, int width, int height, bool dark);
bool network_panel_click(int x, int y, int width);
bool network_panel_key(int key);
void network_panel_scroll(int rows);
bool network_panel_tick(void);
bool network_panel_focused(void);
