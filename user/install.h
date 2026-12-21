#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui.h"

int install_panel_height(void);
void install_panel_draw(struct surface *s, int x, int y, int width, bool dark);
bool install_panel_click(int x, int y, int width);
bool install_panel_key(int key);
bool install_panel_focused(void);
bool install_panel_pending(void);
void install_panel_run(void);
