#ifndef PLATFORM_3DS_BOTTOM_SCREEN_H
#define PLATFORM_3DS_BOTTOM_SCREEN_H

#ifdef __3DS__

#include "SDL.h"

typedef void (*n3ds_bottom_screen_menu_callback)(int button, int param);
typedef void (*n3ds_bottom_screen_dialog_callback)(int accepted);

void n3ds_bottom_screen_show_main_menu(n3ds_bottom_screen_menu_callback callback);
int n3ds_bottom_screen_show_quit_dialog(
    int title_group, int title_id, int body_group, int body_id,
    n3ds_bottom_screen_dialog_callback callback);
int n3ds_bottom_screen_show_text_dialog(const uint8_t *title, const uint8_t *body,
    const uint8_t *extra, n3ds_bottom_screen_dialog_callback callback);
int n3ds_bottom_screen_show_message_dialog(int month, int year,
    const uint8_t *title, const uint8_t *body, int advisor,
    int text_id, int param1, int param2,
    n3ds_bottom_screen_dialog_callback callback);
void n3ds_bottom_screen_hide_quit_dialog(void);
void n3ds_bottom_screen_show_graphics_loading(void);
void n3ds_bottom_screen_set_graphics_progress(int progress);
void n3ds_bottom_screen_hide_graphics_loading(void);
void n3ds_bottom_screen_hide_main_menu(void);
int n3ds_bottom_screen_main_menu_active(void);
// True while a loading screen is showing (city load, graphics loading). The
// software cursor is suppressed there: the loading UI is touch-free and a
// stray cursor over it reads as clutter.
int n3ds_bottom_screen_loading_active(void);
void n3ds_bottom_screen_show_city(void);
void n3ds_bottom_screen_hide_city(void);
void n3ds_bottom_screen_show_message_list(void);
int n3ds_bottom_screen_show_file_dialog(int dialog_type);
// Open the file dialog from the city's top-menu dropdown: pops the current
// WINDOW_TOP_MENU first so no stale menu window is left under the dialog.
int n3ds_bottom_screen_show_file_dialog_bottom(int dialog_type);
int n3ds_bottom_screen_city_active(void);
// True while the bottom-screen message list overlay is open. Desktop pauses
// the simulation implicitly (the message list is its own window, and
// game_speed_get_elapsed_ticks() only ticks the WINDOW_CITY family); the 3DS
// list draws over a still-current city window, so the speed code asks this
// to stop ticking while it is up.
int n3ds_bottom_screen_message_list_active(void);
// True while a bottom-screen modal (e.g. the load/save/delete file dialog) is
// open. The city window's background sync uses this to avoid tearing the city
// (and the modal) down when the modal is merely the top window over a paused
// city: the underlying-window redraw would otherwise report the city as
// inactive and hide it.
int n3ds_bottom_screen_has_modal(void);
// Requests a bottom-screen redraw when the city is showing. The city control
// buttons reflect live game state (active construction, undo availability,
// message counts) that can change from top-screen input, e.g. cancelling a
// build tool with right-click; without this the grid keeps its stale state.
void n3ds_bottom_screen_refresh_city(void);
int n3ds_bottom_screen_owns_window_id(Uint32 window_id);
int n3ds_bottom_screen_handle_touch(const SDL_TouchFingerEvent *event, Uint32 event_type);
void n3ds_bottom_screen_render(void);
void n3ds_bottom_screen_shutdown(void);

#endif // __3DS__
#endif // PLATFORM_3DS_BOTTOM_SCREEN_H
