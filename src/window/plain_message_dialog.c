#include "plain_message_dialog.h"

#include "core/image_group.h"
#include "core/string.h"
#include "graphics/graphics.h"
#include "graphics/image_button.h"
#include "graphics/panel.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "input/input.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#endif

static void button_ok(int param1, int param2);

static image_button buttons[] = {
    {223, 140, 39, 26, IB_NORMAL, GROUP_OK_CANCEL_SCROLL_BUTTONS, 0, button_ok, button_none, 1, 0, 1},
};

static struct {
    const uint8_t *title;
    const uint8_t *message;
    const uint8_t *extra;
#ifdef __3DS__
    int bottom_screen;
#endif
} data;

static int init(translation_key title, translation_key message, const uint8_t *extra)
{
    if (window_is(WINDOW_PLAIN_MESSAGE_DIALOG)) {
        // don't show popup over popup
        return 0;
    }
    data.title = translation_for(title);
    data.message = translation_for(message);
    data.extra = extra;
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
    graphics_in_dialog();
    outer_panel_draw(80, 80, 30, 12);
    text_draw_centered(data.title, 80, 100, 480, FONT_LARGE_BLACK, 0);
    text_draw_multiline(data.message, 100, 140, 450, FONT_NORMAL_BLACK, 0);
    if (data.extra) {
        text_draw_centered(data.extra, 100, 180, 450, FONT_NORMAL_BLACK, 0);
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
    image_buttons_draw(80, 80, buttons, 1);
    graphics_reset_dialog();
}

static void close(void)
{
    window_go_back();
#ifdef __3DS__
    if (data.bottom_screen) {
        n3ds_bottom_screen_hide_quit_dialog();
        data.bottom_screen = 0;
    }
#endif
}

#ifdef __3DS__
static void text_dialog_touch(int accepted)
{
    close();
}
#endif

static void handle_input(const mouse *m, const hotkeys *h)
{
#ifdef __3DS__
    if (data.bottom_screen) {
        // The bottom screen owns the buttons; the top screen just needs to
        // honour back/enter.
        if (input_go_back_requested(m, h) || h->enter_pressed) {
            close();
        }
        return;
    }
#endif
    if (image_buttons_handle_mouse(mouse_in_dialog(m), 80, 80, buttons, 1, 0)) {
        return;
    }
    if (input_go_back_requested(m, h) || h->enter_pressed) {
        close();
    }
}

static void button_ok(int param1, int param2)
{
    close();
}

static void show_window(void)
{
    window_type window = {
        WINDOW_PLAIN_MESSAGE_DIALOG,
        draw_background,
        draw_foreground,
        handle_input
    };
    window_show(&window);
}

void window_plain_message_dialog_show(translation_key title, translation_key message)
{
    if (init(title, message, 0)) {
#ifdef __3DS__
        data.bottom_screen = n3ds_bottom_screen_show_text_dialog(
            data.title, data.message, data.extra, text_dialog_touch);
#endif
        show_window();
    }
}

void window_plain_message_dialog_show_with_extra(translation_key title, translation_key message, const uint8_t *extra)
{
    if (init(title, message, extra)) {
#ifdef __3DS__
        data.bottom_screen = n3ds_bottom_screen_show_text_dialog(
            data.title, data.message, data.extra, text_dialog_touch);
#endif
        show_window();
    }
}
