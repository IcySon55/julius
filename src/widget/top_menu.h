#ifndef WINDOW_TOP_MENU_H
#define WINDOW_TOP_MENU_H

#include "graphics/tooltip.h"
#include "input/hotkey.h"
#include "input/mouse.h"

void widget_top_menu_draw(int force);
int widget_top_menu_handle_input(const mouse *m, const hotkeys *h);
int widget_top_menu_get_tooltip_text(tooltip_context *c);

// Dropdown menu support for the 3DS bottom screen: the menu contents and
// handlers live here; the bottom screen draws and hit-tests the list itself.
void widget_top_menu_init(void);
int widget_top_menu_item_info(
    int menu_id, int visible_index, int *text_group, int *text_number);
void widget_top_menu_item_activate(int menu_id, int visible_index);

#endif // WINDOW_TOP_MENU_H
