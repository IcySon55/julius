#include "popup_dialog.h"

#include "core/image_group.h"
#include "graphics/graphics.h"
#include "graphics/image_button.h"
#include "graphics/lang_text.h"
#include "graphics/panel.h"
#include "graphics/window.h"
#include "input/input.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#endif

#define GROUP 5

#define PROCEED_GROUP 43
#define PROCEED_TEXT 5

static void button_ok(int param1, int param2);
static void button_cancel(int param1, int param2);
static void confirm(void);

static image_button buttons[] = {
    {192, 100, 39, 26, IB_NORMAL, GROUP_OK_CANCEL_SCROLL_BUTTONS, 0, button_ok, button_none, 1, 0, 1},
    {256, 100, 39, 26, IB_NORMAL, GROUP_OK_CANCEL_SCROLL_BUTTONS, 4, button_cancel, button_none, 0, 0, 1},
};

static struct {
    popup_dialog_type type;
    int custom_text_group;
    int custom_text_id;
    int ok_clicked;
    void (*close_func)(int accepted);
    int has_buttons;
#ifdef __3DS__
    int bottom_screen;
#endif
} data;

static int init(popup_dialog_type type, int custom_text_group, int custom_text_id,
        void (*close_func)(int accepted), int has_ok_cancel_buttons)
{
    if (window_is(WINDOW_POPUP_DIALOG)) {
        // don't show popup over popup
        return 0;
    }
    data.type = type;
    data.custom_text_group = custom_text_group;
    data.custom_text_id = custom_text_id;
    data.ok_clicked = 0;
    data.close_func = close_func;
    data.has_buttons = has_ok_cancel_buttons;
#ifdef __3DS__
    data.bottom_screen = 0;
#endif
    return 1;
}

static void draw_background(void)
{
#ifdef __3DS__
    if (data.bottom_screen) {
        return;
    }
#endif
    window_draw_underlying_window();
    graphics_in_dialog();
    outer_panel_draw(80, 80, 30, 10);
    if (data.type >= 0) {
        lang_text_draw_centered(GROUP, data.type, 80, 100, 480, FONT_LARGE_BLACK);
        if (lang_text_get_width(GROUP, data.type + 1, FONT_NORMAL_BLACK) >= 420) {
            lang_text_draw_multiline(GROUP, data.type + 1, 110, 140, 420, FONT_NORMAL_BLACK);
        } else {
            lang_text_draw_centered(GROUP, data.type + 1, 80, 140, 480, FONT_NORMAL_BLACK);
        }
    } else {
        lang_text_draw_centered(data.custom_text_group, data.custom_text_id, 80, 100, 480, FONT_LARGE_BLACK);
        lang_text_draw_centered(PROCEED_GROUP, PROCEED_TEXT, 80, 140, 480, FONT_NORMAL_BLACK);
    }
    graphics_reset_dialog();
}

static void draw_foreground(void)
{
#ifdef __3DS__
    if (data.bottom_screen) {
        return;
    }
#endif
    graphics_in_dialog();
    if (data.has_buttons) {
        image_buttons_draw(80, 80, buttons, 2);
    } else {
        lang_text_draw_centered(13, 1, 80, 208, 480, FONT_NORMAL_BLACK);
    }
    graphics_reset_dialog();
}

static void handle_input(const mouse *m, const hotkeys *h)
{
#ifdef __3DS__
    if (data.bottom_screen) {
        if (input_go_back_requested(m, h)) {
            window_go_back();
            n3ds_bottom_screen_hide_quit_dialog();
            data.close_func(0);
        } else if (h->enter_pressed) {
            confirm();
        }
        return;
    }
#endif
    if (data.has_buttons && image_buttons_handle_mouse(mouse_in_dialog(m), 80, 80, buttons, 2, 0)) {
        return;
    }
    if (input_go_back_requested(m, h)) {
        data.close_func(0);
        window_go_back();
    }
    if (h->enter_pressed) {
        confirm();
    }
}

static void button_ok(int param1, int param2)
{
    confirm();
}

static void button_cancel(int param1, int param2)
{
    window_go_back();
#ifdef __3DS__
    if (data.bottom_screen) {
        n3ds_bottom_screen_hide_quit_dialog();
    }
#endif
    data.close_func(0);
}

static void confirm(void)
{
    window_go_back();
#ifdef __3DS__
    if (data.bottom_screen) {
        n3ds_bottom_screen_hide_quit_dialog();
    }
#endif
    data.close_func(1);
}

#ifdef __3DS__
static void popup_dialog_touch(int accepted)
{
    if (accepted) {
        confirm();
    } else {
        button_cancel(0, 0);
    }
}
#endif

void window_popup_dialog_show(popup_dialog_type type,
        void (*close_func)(int accepted), int has_ok_cancel_buttons)
{
    if (init(type, 0, 0, close_func, has_ok_cancel_buttons)) {
#ifdef __3DS__
        // All buttoned confirmations render on the bottom screen where the
        // touch controls live; buttonless ones stay on the top screen.
        if (has_ok_cancel_buttons) {
            data.bottom_screen = n3ds_bottom_screen_show_quit_dialog(
                GROUP, type, GROUP, type + 1, popup_dialog_touch);
        }
#endif
        window_type window = {
            WINDOW_POPUP_DIALOG,
            draw_background,
            draw_foreground,
            handle_input
        };
        window_show(&window);
    }
}

void window_popup_dialog_show_confirmation(int text_group, int text_id,
        void (*close_func)(int accepted))
{
    if (init(POPUP_DIALOG_NONE, text_group, text_id, close_func, 1)) {
#ifdef __3DS__
        data.bottom_screen = n3ds_bottom_screen_show_quit_dialog(
            text_group, text_id, PROCEED_GROUP, PROCEED_TEXT, popup_dialog_touch);
#endif
        window_type window = {
            WINDOW_POPUP_DIALOG,
            draw_background,
            draw_foreground,
            handle_input
        };
        window_show(&window);
    }
}
