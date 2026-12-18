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
void widget_top_menu_click(int menu_id, int visible_index);
#ifdef __3DS__
// Push/pop the real WINDOW_TOP_MENU in bottom-screen mode so the city pauses
// while the dropdown is open. Pair open with close; activation goes through
// widget_top_menu_click after closing (see the bottom screen's close_open_menu).
void widget_top_menu_open_bottom(int menu_id);
void widget_top_menu_close_bottom(void);
#endif

#endif // WINDOW_TOP_MENU_H
