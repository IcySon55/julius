#include "game.h"

#include "building/model.h"
#include "city/view.h"
#include "core/config.h"
#include "core/hotkey_config.h"
#include "core/image.h"
#include "core/lang.h"
#include "core/locale.h"
#include "core/log.h"
#include "core/random.h"
#include "editor/editor.h"
#include "figure/type.h"
#include "game/animation.h"
#include "game/file.h"
#include "game/file_editor.h"
#include "game/settings.h"
#include "game/speed.h"
#include "game/state.h"
#include "game/tick.h"
#include "graphics/font.h"
#include "graphics/video.h"
#include "graphics/window.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#include "platform/screen.h"
#endif
#include "scenario/property.h"
#include "scenario/scenario.h"
#include "sound/city.h"
#include "sound/system.h"
#include "translation/translation.h"
#include "window/editor/map.h"
#include "window/logo.h"
#include "window/main_menu.h"
#ifdef __3DS__
#include "platform/file_manager_cache.h"
#endif

#ifdef __3DS__
static void add_startup_asset(image_startup_asset *assets, int *count, int group, int offset)
{
    for (int i = 0; i < *count; i++) {
        if (assets[i].group == group && assets[i].offset == offset) {
            return;
        }
    }
    assets[*count].group = group;
    assets[*count].offset = offset;
    (*count)++;
}

static int load_startup_assets(void)
{
    static const uint8_t loading_text[] = "Loading...";
    image_startup_asset assets[32];
    int count = 0;
    add_startup_asset(assets, &count, GROUP_LOGO, 0);
    add_startup_asset(assets, &count, GROUP_PANEL_BUTTON, 0);
    add_startup_asset(assets, &count, GROUP_PANEL_BUTTON, 1);
    add_startup_asset(assets, &count, GROUP_PANEL_BUTTON, 2);

    const font_definition *font = font_definition_for(FONT_NORMAL_PLAIN);
    for (int i = 0; loading_text[i];) {
        int num_bytes = 1;
        int image_offset = font_letter_id(font, &loading_text[i], &num_bytes);
        if (image_offset >= 0) {
            add_startup_asset(assets, &count, GROUP_FONT, image_offset);
        }
        i += num_bytes;
    }
    return image_load_startup_assets(CLIMATE_CENTRAL, assets, count);
}

// Startup progress is allocated across phases so the bar advances smoothly
// and monotonically from 0 to 100. The ranges below leave the tail of the bar
// for the dialog-graphics cache and the file-cache scan that run after the
// main, enemy, and font graphics are loaded.
#define PROGRESS_GRAPHICS_END 70
#define PROGRESS_ENEMY_END    77
#define PROGRESS_FONT_END     90
#define PROGRESS_CACHE_END    98
// PROGRESS_CACHE_END..100 is the file-cache directory scan.

// UI graphics (buttons, icons, panels, message popups) are stored as external
// bitmaps that the engine would otherwise re-read and re-decode from the SD
// card on every draw. Cache them all here, during startup, so the file dialog
// and the first message popup draw from memory instead of stalling on I/O.
// image_cache_group reports per-image progress, mapped into the
// PROGRESS_FONT_END..PROGRESS_CACHE_END band of the startup bar.
// The dialog graphics are cached as one weighted unit: the bar tracks the
// total bytes of external bitmaps decoded across all groups, not the group
// index, so it advances in proportion to the real work instead of stopping on
// heavy groups and jumping on trivial ones. cache_base is the bytes of prior
// groups and cache_total the grand total, both fixed before caching starts;
// image_cache_group's per-image callback supplies the current group's running
// byte count, so progress moves smoothly within a group as well as across.
static int cache_base;
static int cache_total;

static void render_cache_progress(int group_done, int group_total)
{
    (void) group_total; // per-group byte tally; cache_total is the grand total.
    if (cache_total <= 0) {
        return;
    }
    int percent = (cache_base + group_done) * 100 / cache_total;
    n3ds_bottom_screen_set_graphics_progress(
        PROGRESS_FONT_END + percent * (PROGRESS_CACHE_END - PROGRESS_FONT_END) / 100);
}

// Bytes of external image data in a group, used to weight the cache progress.
static int group_external_bytes(int group, int count)
{
    int base = image_group(group);
    int bytes = 0;
    for (int i = 0; i < count; i++) {
        int id = base + i;
        if (id < 0) {
            break;
        }
        const image *img = image_get(id);
        if (img && img->draw.is_external) {
            bytes += img->draw.data_length;
        }
    }
    return bytes;
}

static void cache_dialog_graphics(void)
{
    static const struct { int group; int count; } groups[] = {
        {GROUP_CONTEXT_ICONS, 30},
        {GROUP_OK_CANCEL_SCROLL_BUTTONS, 40},
        {GROUP_MESSAGE_ADVISOR_BUTTONS, 30},
        {GROUP_ARROW_MESSAGE_PROBLEMS, 24},
        {GROUP_MESSAGE_IMAGES, 32},
        {GROUP_PANEL_WINDOWS, 40},
        {GROUP_LABOR_PRIORITY_LOCK, 20}
    };
    const int group_count = (int) (sizeof(groups) / sizeof(groups[0]));

    // Weight the bar by total external bytes so the cache phase moves in step
    // with the actual decode work across every group. Tally each group's cost
    // once, then cache in order.
    int group_bytes[sizeof(groups) / sizeof(groups[0])];
    cache_total = 0;
    for (int i = 0; i < group_count; i++) {
        group_bytes[i] = group_external_bytes(groups[i].group, groups[i].count);
        cache_total += group_bytes[i];
    }

    cache_base = 0;
    for (int i = 0; i < group_count; i++) {
        image_cache_group(groups[i].group, groups[i].count, render_cache_progress);
        cache_base += group_bytes[i];
    }
    // Ensure the band ends exactly at PROGRESS_CACHE_END even if the last
    // image's callback rounded short.
    n3ds_bottom_screen_set_graphics_progress(PROGRESS_CACHE_END);
}

static void render_graphics_loading_progress(int progress)
{
    n3ds_bottom_screen_set_graphics_progress(progress * PROGRESS_GRAPHICS_END / 100);
}

static void render_enemy_loading_progress(int progress)
{
    n3ds_bottom_screen_set_graphics_progress(
        PROGRESS_GRAPHICS_END + progress * (PROGRESS_ENEMY_END - PROGRESS_GRAPHICS_END) / 100);
}

static void render_font_loading_progress(int progress)
{
    n3ds_bottom_screen_set_graphics_progress(
        PROGRESS_ENEMY_END + progress * (PROGRESS_FONT_END - PROGRESS_ENEMY_END) / 100);
}

static void yield_graphics_loading(void)
{
    SDL_Delay(1);
}
#endif

static void errlog(const char *msg)
{
    log_error(msg, 0, 0);
}

static encoding_type update_encoding(void)
{
    language_type language = locale_determine_language();
    encoding_type encoding = encoding_determine(language);
    log_info("Detected encoding:", 0, encoding);
    font_set_encoding(encoding);
    translation_load(language);
    return encoding;
}

int game_pre_init(void)
{
    settings_load();
    config_load();
    hotkey_config_load();
    scenario_settings_init();
    game_state_unpause();

    if (!lang_load(0)) {
        errlog("'c3.eng' or 'c3_mm.eng' files not found or too large.");
        return 0;
    }
    update_encoding();
    random_init();
    return 1;
}

static int is_unpatched(void)
{
    const uint8_t *delete_game = lang_get_string(1, 6);
    const uint8_t *option_menu = lang_get_string(2, 0);
    const uint8_t *difficulty_option = lang_get_string(2, 6);
    const uint8_t *help_menu = lang_get_string(3, 0);
    // Without patch, the difficulty option string does not exist and
    // getting it "falls through" to the next text group, or, for some
    // languages (pt_BR): delete game falls through to option menu
    return difficulty_option == help_menu || delete_game == option_menu;
}

int game_init(void)
{
    if (!image_init()) {
        errlog("unable to init graphics");
        return 0;
    }
#ifdef __3DS__
    image_set_load_yield_callback(yield_graphics_loading);
    if (!load_startup_assets()) {
        errlog("unable to load startup graphics");
        return 0;
    }
    n3ds_bottom_screen_show_graphics_loading();
    window_logo_draw_loading();
    platform_screen_update();
    platform_screen_render();
    n3ds_bottom_screen_render();
    sound_system_init();
    window_logo_start_loading();
    if (!image_load_climate_with_progress(
        CLIMATE_CENTRAL, 0, 1, render_graphics_loading_progress)) {
#else
    if (!image_load_climate(CLIMATE_CENTRAL, 0, 1)) {
#endif
        errlog("unable to load main graphics");
        return 0;
    }
#ifdef __3DS__
    if (!image_load_enemy_with_progress(ENEMY_0_BARBARIAN, render_enemy_loading_progress)) {
#else
    if (!image_load_enemy(ENEMY_0_BARBARIAN)) {
#endif
        errlog("unable to load enemy graphics");
        return 0;
    }
    int missing_fonts = 0;
#ifdef __3DS__
    if (!image_load_fonts_with_progress(encoding_get(), render_font_loading_progress)) {
#else
    if (!image_load_fonts(encoding_get())) {
#endif
        errlog("unable to load font graphics");
        if (encoding_get() == ENCODING_KOREAN || encoding_get() == ENCODING_JAPANESE) {
            missing_fonts = 1;
        } else {
            return 0;
        }
    }

    if (!model_load()) {
        errlog("unable to load c3_model.txt");
        return 0;
    }
#ifdef __3DS__
    // Pre-decode the dialog and message-popup graphics into the external
    // bitmap cache while the loading screen is still up. Without this the
    // first file dialog and first message popup each stall while their
    // button/icon/panel bitmaps are read and expanded from the SD card.
    // cache_dialog_graphics leaves the bar at PROGRESS_CACHE_END when done.
    cache_dialog_graphics();

    // The file cache (USE_FILE_CACHE) scans the SD card lazily on the first
    // directory listing, which stalls the first file dialog for seconds and
    // also slows down sound path resolution on first play. Warm the base
    // directory's cache here, while the loading screen is still up, so the
    // scan is not paid when the player opens a file dialog or hears the
    // first sound effect. It is a single directory pass, so it fills the last
    // band of the bar (PROGRESS_CACHE_END..100).
    platform_file_manager_cache_warm_base_dir();
    n3ds_bottom_screen_set_graphics_progress(100);
#endif

    game_state_init();
#ifdef __3DS__
    n3ds_bottom_screen_hide_graphics_loading();
    window_main_menu_show(0);
    window_logo_show_startup_message(missing_fonts ? MESSAGE_MISSING_FONTS :
        (is_unpatched() ? MESSAGE_MISSING_PATCH : MESSAGE_NONE));
#else
    sound_system_init();
    window_logo_show(missing_fonts ? MESSAGE_MISSING_FONTS : (is_unpatched() ? MESSAGE_MISSING_PATCH : MESSAGE_NONE));
#endif

    return 1;
}

static int reload_language(int is_editor, int reload_images)
{
    if (!lang_load(is_editor)) {
        if (is_editor) {
            errlog("'c3_map.eng' or 'c3_map_mm.eng' files not found or too large.");
        } else {
            errlog("'c3.eng' or 'c3_mm.eng' files not found or too large.");
        }
        return 0;
    }
    encoding_type encoding = update_encoding();

    if (!image_load_fonts(encoding)) {
        errlog("unable to load font graphics");
        return 0;
    }
    if (!image_load_climate(CLIMATE_CENTRAL, is_editor, reload_images)) {
        errlog("unable to load main graphics");
        return 0;
    }
    return 1;
}

int game_init_editor(void)
{
    if (!reload_language(1, 0)) {
        return 0;
    }

    game_file_editor_clear_data();
    game_file_editor_create_scenario(2);

    if (city_view_is_sidebar_collapsed()) {
        city_view_toggle_sidebar();
    }

    editor_set_active(1);
    window_editor_map_show();
    return 1;
}

void game_exit_editor(void)
{
    if (!reload_language(0, 0)) {
        return;
    }
    editor_set_active(0);
    window_main_menu_show(1);
}

int game_reload_language(void)
{
    return reload_language(0, 1);
}

void game_run(void)
{
    game_animation_update();
    int num_ticks = game_speed_get_elapsed_ticks();
    for (int i = 0; i < num_ticks; i++) {
        game_tick_run();
        game_file_write_mission_saved_game();

        if (window_is_invalid()) {
            break;
        }
    }
}

void game_draw(void)
{
    window_draw(0);
    sound_city_play();
}

void game_exit(void)
{
    video_shutdown();
    // Silence audio before the SD-card writes below: the mixer thread and the
    // DSP are the only things on this path the next app (the HOME menu, whose
    // audio hiccups if we hand it a half-torn-down sound system) still shares
    // with us, so stop them first and save last.
    sound_system_shutdown();
    settings_save();
    config_save();
}
