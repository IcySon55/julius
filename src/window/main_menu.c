#include "main_menu.h"

#include "core/string.h"
#include "editor/editor.h"
#include "game/game.h"
#include "game/system.h"
#include "graphics/generic_button.h"
#include "graphics/graphics.h"
#include "graphics/image.h"
#include "graphics/image_button.h"
#include "graphics/lang_text.h"
#include "graphics/panel.h"
#include "graphics/text.h"
#include "graphics/screen.h"
#include "graphics/window.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#endif
#include "sound/music.h"
#include "window/cck_selection.h"
#include "window/config.h"
#include "window/file_dialog.h"
#include "window/new_career.h"
#include "window/plain_message_dialog.h"
#include "window/popup_dialog.h"

#define MAX_BUTTONS 6

static void button_click(int type, int param2);

static int focus_button_id;

static generic_button buttons[] = {
    {192, 100, 256, 25, button_click, button_none, 1, 0},
    {192, 140, 256, 25, button_click, button_none, 2, 0},
    {192, 180, 256, 25, button_click, button_none, 3, 0},
    {192, 220, 256, 25, button_click, button_none, 4, 0},
    {192, 260, 256, 25, button_click, button_none, 5, 0},
    {192, 300, 256, 25, button_click, button_none, 6, 0},
};

static void draw_version_string(void)
{
    uint8_t version_string[100] = "Julius v";
    int version_prefix_length = string_length(version_string);

    string_copy(string_from_ascii(system_version()), version_string + version_prefix_length, 99);

#ifdef __3DS__
    // The 3DS top screen is small; draw the version at double size. It sits
    // over the backdrop art, so it always gets the white backing box (even
    // in release builds) to stay readable.
    {
        int box_w = 2 * text_get_width(version_string, FONT_SMALL_PLAIN) + 14;
        int box_h = 36;
        int box_y = screen_height() - box_h - 4;
        graphics_draw_rect(10, box_y, box_w, box_h, COLOR_BLACK);
        graphics_fill_rect(11, box_y + 1, box_w - 2, box_h - 2, COLOR_WHITE);
        text_draw_scaled_2x(version_string, 18, box_y + 8, FONT_SMALL_PLAIN, COLOR_BLACK);
    }
#else
    int text_y = screen_height() - 30;
    int text_width = text_get_width(version_string, FONT_SMALL_PLAIN);
    if (text_y <= 500 && (screen_width() - 640) / 2 < text_width + 18) {
        graphics_draw_rect(10, text_y, text_width + 14, 20, COLOR_BLACK);
        graphics_fill_rect(11, text_y + 1, text_width + 12, 18, COLOR_WHITE);
        text_draw(version_string, 18, text_y + 6, FONT_SMALL_PLAIN, COLOR_BLACK);
    } else {
        text_draw(version_string, 18, text_y + 6, FONT_SMALL_PLAIN, COLOR_FONT_LIGHT_GRAY);
    }
#endif
}

static void draw_background(void)
{
    graphics_clear_screen();
    graphics_in_dialog();
    image_draw(image_group(GROUP_MAIN_MENU_BACKGROUND), 0, 0);
    graphics_reset_dialog();
    if (window_is(WINDOW_MAIN_MENU)) {
#ifdef __3DS__
        if (!n3ds_bottom_screen_main_menu_active()) {
            n3ds_bottom_screen_show_main_menu(button_click);
        }
#endif
        draw_version_string();
    }
}

static void draw_foreground(void)
{
#ifdef __3DS__
    if (n3ds_bottom_screen_main_menu_active()) {
        return;
    }
#endif
    graphics_in_dialog();

    for (int i = 0; i < MAX_BUTTONS; i++) {
        large_label_draw(buttons[i].x, buttons[i].y, buttons[i].width / BLOCK_SIZE, focus_button_id == i + 1 ? 1 : 0);
    }

    lang_text_draw_centered(30, 1, 192, 107, 256, FONT_NORMAL_GREEN);
    lang_text_draw_centered(30, 2, 192, 147, 256, FONT_NORMAL_GREEN);
    lang_text_draw_centered(30, 3, 192, 187, 256, FONT_NORMAL_GREEN);
    lang_text_draw_centered(9, 8, 192, 227, 256, FONT_NORMAL_GREEN);
    lang_text_draw_centered(2, 0, 192, 267, 256, FONT_NORMAL_GREEN);
    lang_text_draw_centered(30, 5, 192, 307, 256, FONT_NORMAL_GREEN);

    graphics_reset_dialog();
}

static void handle_input(const mouse *m, const hotkeys *h)
{
#ifdef __3DS__
    if (!n3ds_bottom_screen_main_menu_active() &&
        generic_buttons_handle_mouse(mouse_in_dialog(m), 0, 0, buttons, MAX_BUTTONS, &focus_button_id)) {
#else
    if (generic_buttons_handle_mouse(mouse_in_dialog(m), 0, 0, buttons, MAX_BUTTONS, &focus_button_id)) {
#endif
        return;
    }
    if (h->escape_pressed) {
#ifdef __3DS__
        n3ds_bottom_screen_hide_main_menu();
#endif
        hotkey_handle_escape();
    }
    if (h->load_file) {
#ifdef __3DS__
        if (!n3ds_bottom_screen_show_file_dialog(FILE_DIALOG_LOAD))
#endif
        {
            n3ds_bottom_screen_hide_main_menu();
            window_file_dialog_show(FILE_TYPE_SAVED_GAME, FILE_DIALOG_LOAD);
        }
    }
}

static void confirm_exit(int accepted)
{
    if (accepted) {
        system_exit();
    }
}

static void button_click(int type, int param2)
{
#ifdef __3DS__
    if (type == 2 && n3ds_bottom_screen_show_file_dialog(FILE_DIALOG_LOAD)) {
        // The dialog took over the bottom screen; keep the main menu's
        // callback so cancelling the dialog returns to the menu buttons.
        return;
    }
    n3ds_bottom_screen_hide_main_menu();
#endif
    if (type == 1) {
        window_new_career_show();
    } else if (type == 2) {
        window_file_dialog_show(FILE_TYPE_SAVED_GAME, FILE_DIALOG_LOAD);
    } else if (type == 3) {
        window_cck_selection_show();
    } else if (type == 4) {
        if (!editor_is_present() || !game_init_editor()) {
            window_plain_message_dialog_show(
                TR_NO_EDITOR_TITLE, TR_NO_EDITOR_MESSAGE);
        } else {
            sound_music_play_editor();
        }
    } else if (type == 5) {
        window_config_show();
    } else if (type == 6) {
        window_popup_dialog_show(POPUP_DIALOG_QUIT, confirm_exit, 1);
    }
}

void window_main_menu_show(int restart_music)
{
#ifdef __3DS__
    n3ds_bottom_screen_show_main_menu(button_click);
#endif
    if (restart_music) {
        sound_music_play_intro();
    }
    window_type window = {
        WINDOW_MAIN_MENU,
        draw_background,
        draw_foreground,
        handle_input
    };
    window_show(&window);
}
