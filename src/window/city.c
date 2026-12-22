#include "city.h"

#include "building/clone.h"
#include "building/construction.h"
#include "building/menu.h"
#include "city/message.h"
#include "city/victory.h"
#include "city/view.h"
#include "city/warning.h"
#include "core/config.h"
#include "core/image.h"
#include "core/image_group.h"
#include "figure/formation.h"
#include "figure/formation_legion.h"
#include "game/orientation.h"
#include "game/settings.h"
#include "game/state.h"
#include "game/time.h"
#include "graphics/graphics.h"
#include "graphics/lang_text.h"
#include "graphics/panel.h"
#include "graphics/screen.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "map/bookmark.h"
#include "map/grid.h"
#include "scenario/building.h"
#include "scenario/criteria.h"
#include "sound/device.h"
#include "sound/effect.h"
#include "widget/city.h"
#include "widget/city_with_overlay.h"
#include "widget/top_menu.h"
#include "widget/sidebar/city.h"
#include "widget/sidebar/military.h"
#include "window/advisors.h"
#include "window/file_dialog.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#endif

#ifdef __3DS__
// On the 3DS the city sidebar is replaced by a bottom-screen minimap and
// control panel, so keep that in sync with the active window.
static void sync_bottom_screen_city(void)
{
    if (window_is(WINDOW_CITY) || window_is(WINDOW_CITY_MILITARY)) {
        n3ds_bottom_screen_show_city();
        // draw_background only runs when the window is invalidated, which is
        // exactly when game state the bottom-screen control buttons reflect
        // has changed (cancelling a build tool, undo, new messages, a build
        // becoming unavailable). Ask for a redraw so they stay live; right-
        // click cancellations on the top screen produce no touch event that
        // would otherwise trigger it.
        n3ds_bottom_screen_refresh_city();
    } else if (n3ds_bottom_screen_has_modal()) {
        // A bottom-screen modal (the load/save/delete file dialog) is the top
        // window. The city is still drawn underneath it but is no longer the
        // current window, so without this guard the underlying-window redraw
        // would call hide_city and tear the modal down. Keep the city state
        // (and the modal) intact while it is merely paused behind the modal.
    } else {
        n3ds_bottom_screen_hide_city();
    }
}
#endif

static void draw_background(void)
{
#ifdef __3DS__
    sync_bottom_screen_city();
#else
    widget_sidebar_city_draw_background();
    widget_top_menu_draw(1);
#endif
}

static void draw_background_military(void)
{
#ifdef __3DS__
    sync_bottom_screen_city();
#else
    if (config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR)) {
        widget_sidebar_military_draw_background();
    } else {
        widget_sidebar_city_draw_background();
    }
    widget_top_menu_draw(1);
#endif
}

#ifndef __3DS__
// On the 3DS the pause state is shown on the bottom screen instead, and the
// only caller (draw_foreground) is wrapped in #ifndef __3DS__ too, so the
// banner and its helper do not exist in the 3DS build at all.
static int center_in_city(int element_width_pixels)
{
    int x, y, width, height;
    city_view_get_viewport(&x, &y, &width, &height);
    int margin = (width - element_width_pixels) / 2;
    return x + margin;
}

static void draw_paused_banner(void)
{
    if (game_state_is_paused()) {
        int x_offset = center_in_city(448);
        outer_panel_draw(x_offset, 40, 28, 3);
        lang_text_draw_centered(13, 2, x_offset, 58, 448, FONT_NORMAL_BLACK);
    }
}
#endif

static void draw_time_left(void)
{
    // Desktop positions this readout just below the top menu bar (label at
    // y=25, text at y=29); the 3DS top screen has no top menu, so it sits
    // flush at the top instead.
#ifdef __3DS__
    int label_y = 0;
    int text_y = 4;
#else
    int label_y = 25;
    int text_y = 29;
#endif
    if (scenario_criteria_time_limit_enabled() && !city_victory_has_won()) {
        int years;
        if (scenario_criteria_max_year() <= game_time_year() + 1) {
            years = 0;
        } else {
            years = scenario_criteria_max_year() - game_time_year() - 1;
        }
        int total_months = 12 - game_time_month() + 12 * years;
        label_draw(1, label_y, 15, 1);
        int width = lang_text_draw(6, 2, 6, text_y, FONT_NORMAL_BLACK);
        text_draw_number(total_months, '@', " ", 6 + width, text_y, FONT_NORMAL_BLACK);
    } else if (scenario_criteria_survival_enabled() && !city_victory_has_won()) {
        int years;
        if (scenario_criteria_max_year() <= game_time_year() + 1) {
            years = 0;
        } else {
            years = scenario_criteria_max_year() - game_time_year() - 1;
        }
        int total_months = 12 - game_time_month() + 12 * years;
        label_draw(1, label_y, 15, 1);
        int width = lang_text_draw(6, 3, 6, text_y, FONT_NORMAL_BLACK);
        text_draw_number(total_months, '@', " ", 6 + width, text_y, FONT_NORMAL_BLACK);
    }
}

#ifdef __3DS__
// Warm up message popup resources to avoid freezes on first message popup.
// The image engine decodes external graphics from the SD card lazily on the
// first draw (image_data -> load_external_data), and the sound backend
// resolves and loads sound channels on the first play. On the slower SD
// path this makes the first popup (and the first icon sound) stall the
// city for seconds. When the city is shown we touch the exact image ids
// and sound channels the message dialog, message list, and their buttons
// use, once, so the stalls happen on city load instead of mid-game.
static void warmup_message_resources(void)
{
    // Cache the message-popup graphics into the external bitmap cache. These
    // are usually already cached at startup (game.c caches them), so this is
    // a cheap no-op then; it is kept as a safety net in case the cache was
    // full or the climate reloaded and dropped the cached pixels.
    image_cache_group(GROUP_MESSAGE_ADVISOR_BUTTONS, 30, 0);
    image_cache_group(GROUP_ARROW_MESSAGE_PROBLEMS, 24, 0);
    image_cache_group(GROUP_CONTEXT_ICONS, 24, 0);
    image_cache_group(GROUP_MESSAGE_IMAGES, 32, 0);

    // Pre-load the sound channels a popup can trigger: the icon sound the
    // bottom screen's buttons play, and the fanfares a new message posts
    // with. Loading (without playing) keeps the decoded chunks cached, so
    // the first popup plays them without an SD-card stall.
    const int channels[] = {
        SOUND_EFFECT_ICON,
        SOUND_EFFECT_FANFARE,
        SOUND_EFFECT_FANFARE_URGENT
    };
    sound_device_warm_channels(channels, 3);
}
#endif

static void draw_speedrun_info(void)
{
    if (config_get(CONFIG_UI_SHOW_SPEEDRUN_INFO)) {
        int s_height = screen_height();
        large_label_draw(0, s_height - 25, 10, 0);
        lang_text_draw_centered(153, setting_difficulty() + 1, 4, s_height - 18, 150, FONT_NORMAL_WHITE);
    }
}

static void draw_foreground(void)
{
#ifndef __3DS__
    widget_top_menu_draw(0);
#endif
    window_city_draw();
#ifndef __3DS__
    widget_sidebar_city_draw_foreground();
#endif
    draw_speedrun_info();
    if (window_is(WINDOW_CITY) || window_is(WINDOW_CITY_MILITARY)) {
        draw_time_left();
#ifndef __3DS__
        if (mouse_get()->is_touch) {
            widget_city_draw_touch_buttons();
        } else {
            draw_paused_banner();
        }
#endif
    }
    widget_city_draw_construction_cost_and_size();
    if (window_is(WINDOW_CITY)) {
        city_message_process_queue();
    }
}

static void draw_foreground_military(void)
{
#ifndef __3DS__
    widget_top_menu_draw(0);
#endif
    window_city_draw();
#ifndef __3DS__
    if (config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR)) {
        widget_sidebar_military_draw_foreground();
    } else {
        widget_sidebar_city_draw_foreground();
    }
    draw_time_left();
    if (mouse_get()->is_touch) {
        widget_city_draw_touch_buttons();
    } else {
        draw_paused_banner();
    }
#endif
}

static void exit_military_command(void)
{
    if (window_is(WINDOW_CITY_MILITARY)) {
        window_city_show();
    }
}

static void show_overlay(int overlay)
{
    exit_military_command();
    if (game_state_overlay() == overlay) {
        game_state_set_overlay(OVERLAY_NONE);
    } else {
        game_state_set_overlay(overlay);
    }
    city_with_overlay_update();
    window_invalidate();
}

static void cycle_legion(void)
{
    static int current_legion_id = 1;
    if (window_is(WINDOW_CITY) || window_is(WINDOW_CITY_MILITARY)) {
        int legion_id = current_legion_id;
        current_legion_id = 0;
        for (int i = 1; i < MAX_FORMATIONS; i++) {
            legion_id++;
            if (legion_id > MAX_LEGIONS) {
                legion_id = 1;
            }
            const formation *m = formation_get(legion_id);
            if (m->in_use == 1 && !m->is_herd && m->is_legion) {
                if (current_legion_id == 0) {
                    current_legion_id = legion_id;
                    break;
                }
            }
        }
        if (current_legion_id > 0) {
            const formation *m = formation_get(current_legion_id);
            city_view_go_to_grid_offset(map_grid_offset(m->x_home, m->y_home));
            window_city_military_show(current_legion_id);
        }
    }
}

static void toggle_pause(void)
{
    game_state_toggle_paused();
    city_warning_clear_all();
}

static void set_construction_building_type(building_type type)
{
    if (scenario_building_allowed(type) && building_menu_is_enabled(type)) {
        building_construction_cancel();
        building_construction_set_type(type);
        window_request_refresh();
    }
}

static void handle_hotkeys(const hotkeys *h)
{
    if (h->toggle_pause) {
        toggle_pause();
    }
    if (h->decrease_game_speed) {
        setting_decrease_game_speed();
    }
    if (h->increase_game_speed) {
        setting_increase_game_speed();
    }
    if (h->show_overlay) {
        show_overlay(h->show_overlay);
    }
    if (h->toggle_overlay) {
        exit_military_command();
        game_state_toggle_overlay();
        city_with_overlay_update();
        window_invalidate();
    }
    if (h->show_advisor) {
        window_advisors_show_advisor(h->show_advisor);
    }
    if (h->cycle_legion) {
        cycle_legion();
    }
    if (h->rotate_map_left) {
        game_orientation_rotate_left();
        window_invalidate();
    }
    if (h->rotate_map_right) {
        game_orientation_rotate_right();
        window_invalidate();
    }
    if (h->go_to_bookmark) {
        if (map_bookmark_go_to(h->go_to_bookmark - 1)) {
            window_invalidate();
        }
    }
    if (h->set_bookmark) {
        map_bookmark_save(h->set_bookmark - 1);
    }
    if (h->load_file) {
        window_file_dialog_show(FILE_TYPE_SAVED_GAME, FILE_DIALOG_LOAD);
    }
    if (h->save_file) {
        window_file_dialog_show(FILE_TYPE_SAVED_GAME, FILE_DIALOG_SAVE);
    }
    if (h->building) {
        set_construction_building_type(h->building);
    }
    if (h->clone_building) {
        building_type type = building_clone_type_from_grid_offset(widget_city_current_grid_offset());
        if (type) {
            set_construction_building_type(type);
        }
    }
}

static void handle_input(const mouse *m, const hotkeys *h)
{
    handle_hotkeys(h);
#ifndef __3DS__
    if (!building_construction_in_progress()) {
        if (widget_top_menu_handle_input(m, h)) {
            return;
        }
        if (widget_sidebar_city_handle_mouse(m)) {
            return;
        }
    }
#endif
    widget_city_handle_input(m, h);
}

static void handle_input_military(const mouse *m, const hotkeys *h)
{
    handle_hotkeys(h);
#ifndef __3DS__
    if (widget_top_menu_handle_input(m, h)) {
        return;
    }
    if (config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR) && widget_sidebar_military_handle_input(m)) {
        return;
    }
#endif
    widget_city_handle_input_military(m, h, formation_get_selected());
}

static void get_tooltip(tooltip_context *c)
{
    int text_id = widget_top_menu_get_tooltip_text(c);
    if (!text_id) {
        if (config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR) && formation_get_selected()) {
            text_id = widget_sidebar_military_get_tooltip_text(c);
        } else {
            text_id = widget_sidebar_city_get_tooltip_text();
        }
    }
    if (text_id) {
        c->type = TOOLTIP_BUTTON;
        c->text_id = text_id;
        return;
    }
    widget_city_get_tooltip(c);
}

int window_city_military_is_cursor_in_menu(void)
{
    if (!config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR) || !window_is(WINDOW_CITY_MILITARY)) {
        return 0;
    }
    const mouse *m = mouse_get();
    int x, y, width, height;
    city_view_get_viewport(&x, &y, &width, &height);
    return m->x < x || m->x >= width || m->y < y || m->y >= height;
}

void window_city_draw_all(void)
{
    if (formation_get_selected() && config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR)) {
        draw_background_military();
        draw_foreground_military();
    } else {
        draw_background();
        draw_foreground();
    }
}

void window_city_draw_panels(void)
{
    if (formation_get_selected() && config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR)) {
        draw_background_military();
    } else {
        draw_background();
    }
}

void window_city_draw(void)
{
    widget_city_draw();
}

void window_city_show(void)
{
    if (formation_get_selected()) {
        formation_set_selected(0);
        if (config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR) && widget_sidebar_military_exit()) {
            return;
        }
    }
#ifdef __3DS__
    warmup_message_resources();
#endif
    window_type window = {
        WINDOW_CITY,
        draw_background,
        draw_foreground,
        handle_input,
        get_tooltip
    };
    window_show(&window);
}

void window_city_military_show(int legion_formation_id)
{
    if (building_construction_type()) {
        building_construction_cancel();
        building_construction_clear_type();
    }
    formation_set_selected(legion_formation_id);
    if (config_get(CONFIG_UI_SHOW_MILITARY_SIDEBAR) && widget_sidebar_military_enter(legion_formation_id)) {
        return;
    }
    window_type window = {
        WINDOW_CITY_MILITARY,
        draw_background_military,
        draw_foreground_military,
        handle_input_military,
        get_tooltip
    };
    window_show(&window);
}

void window_city_return(void)
{
    int formation_id = formation_get_selected();
    if (formation_id) {
        window_city_military_show(formation_id);
    } else {
        window_city_show();
    }
}
