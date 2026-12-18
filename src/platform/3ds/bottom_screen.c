#include "bottom_screen.h"

#ifdef __3DS__

#include "building/construction.h"
#include "building/menu.h"
#include "city/finance.h"
#include "city/message.h"
#include "city/population.h"
#include "city/view.h"
#include "core/image_group.h"
#include "game/orientation.h"
#include "game/settings.h"
#include "game/state.h"
#include "game/time.h"
#include "game/undo.h"
#include "graphics/graphics.h"
#include "graphics/image.h"
#include "graphics/lang_text.h"
#include "graphics/menu.h"
#include "graphics/panel.h"
#include "graphics/screen.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "input/mouse.h"
#include "platform/3ds/3ds.h"
#include "platform/3ds/bottom_screen_backdrop.h"
#include "scenario/property.h"
#include "sound/effect.h"
#include "widget/minimap.h"
#include "widget/top_menu.h"
#include "window/build_menu.h"
#include "window/city.h"
#include "window/message_list.h"
#include "window/mission_briefing.h"
#include "window/overlay_menu.h"
#include "window/advisors.h"
#include "window/empire.h"

#include <string.h>

#define MENU_BUTTON_COUNT 6
#define MENU_BUTTON_X 32
// 6 buttons x 28px in 240px leaves 72px of slack; splitting it as 11 top,
// five 10px inter-button gaps, and 11 bottom makes the spacing uniform.
#define MENU_BUTTON_Y 12
#define MENU_BUTTON_WIDTH 256
#define MENU_BUTTON_HEIGHT 28
#define MENU_BUTTON_SPACING 38
#define MENU_BUTTON_WIDTH_BLOCKS (MENU_BUTTON_WIDTH / BLOCK_SIZE)
#define QUIT_BUTTON_WIDTH 39
#define QUIT_BUTTON_HEIGHT 26
#define QUIT_BUTTON_Y 171

// In-game bottom-screen layout: minimap on the left, control buttons on the right.
// The minimap lives in the large diamond slot cut into the backdrop (apex at the
// top/bottom, full width at the vertical center); its bounding box is this rect.
#define CITY_MINIMAP_X 0
#define CITY_MINIMAP_Y 56
#define CITY_MINIMAP_WIDTH 184
#define CITY_MINIMAP_HEIGHT 184

// The engine's keyed transparency sentinel (see graphics/image.c). Backdrop
// pixels equal to this are cutouts and are left as-is (the black fill below).
#define BACKDROP_TRANSPARENT 0xf700ff

static const struct {
    int group;
    int id;
} menu_labels[MENU_BUTTON_COUNT] = {
    {30, 1},
    {30, 2},
    {30, 3},
    {9, 8},
    {2, 0},
    {30, 5}
};

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *texture;
static n3ds_bottom_screen_menu_callback menu_callback;
static n3ds_bottom_screen_dialog_callback dialog_callback;
static color_t saved_canvas[N3DS_BOTTOM_WIDTH * N3DS_BOTTOM_HEIGHT];
static int menu_visible;
static int dialog_visible;
static int city_visible;
static int loading_visible;
static int loading_progress;
static int dialog_title_group;
static int dialog_title_id;
static int dialog_message_id;
static int render_pending;
static int focused_button;
static int pressed_button;
static int minimap_drag;
static int minimap_last_x;
static int minimap_last_y;
static int pressed_menubar;
static int open_menu;           // 0 = closed, else 1..4 (File..Advisors)
static int menu_focus_item;     // 1-based visible item under the finger
static int pressed_menu_item;
static const uint8_t loading_text[] = "Loading...";
static const int quit_button_x[] = {60, 220};

static int quit_dialog_button_at(int x, int y)
{
    for (int i = 0; i < 2; i++) {
        if (x >= quit_button_x[i] && x < quit_button_x[i] + QUIT_BUTTON_WIDTH &&
            y >= QUIT_BUTTON_Y && y < QUIT_BUTTON_Y + QUIT_BUTTON_HEIGHT) {
            return i + 1;
        }
    }
    return 0;
}

// In-game bottom-screen control buttons, laid out to match the HUD mockup
// (3ds/samples/bottom_screen_example.png). Each entry is one tap target at a
// fixed slot; build_submenu opens a build-menu page, action_id selects the
// click behaviour in city_button_clicked().
enum {
    CITY_ACTION_NONE = 0,
    CITY_ACTION_MISSION_BRIEFING,
    CITY_ACTION_ROTATE_NORTH,
    CITY_ACTION_ROTATE_LEFT,
    CITY_ACTION_ROTATE_RIGHT,
    CITY_ACTION_OVERLAY,
    CITY_ACTION_BUILD_HOUSING,
    CITY_ACTION_BUILD_LAND,
    CITY_ACTION_BUILD_ROAD,
    CITY_ACTION_BUILD_WATER,
    CITY_ACTION_BUILD_HEALTH,
    CITY_ACTION_BUILD_TEMPLE,
    CITY_ACTION_BUILD_EDUCATION,
    CITY_ACTION_BUILD_ENTERTAINMENT,
    CITY_ACTION_BUILD_GOVERNMENT,
    CITY_ACTION_BUILD_ENGINEERING,
    CITY_ACTION_BUILD_SECURITY,
    CITY_ACTION_BUILD_INDUSTRY,
    CITY_ACTION_CANCEL_UNDO,
    CITY_ACTION_MESSAGES,
    CITY_ACTION_GO_TO_PROBLEM,
    CITY_ACTION_ADVISORS,
    CITY_ACTION_EMPIRE
};

static const struct {
    int x;
    int y;
    int width;
    int height;
    int group;
    int image_id;
    int action;
    int build_submenu;
} city_buttons[] = {
    // Left column: review assignment (scroll) and point view north.
    {4, 56, 33, 22, GROUP_SIDEBAR_BRIEFING_ROTATE_BUTTONS, 0, CITY_ACTION_MISSION_BRIEFING, 0},
    {4, 83, 33, 22, GROUP_SIDEBAR_BRIEFING_ROTATE_BUTTONS, 3, CITY_ACTION_ROTATE_NORTH, 0},
    // Advisors and empire map, matching the desktop sidebar's top buttons
    // (sidebar_advisors_empire group: id 0 advisor, id 3 empire), 71x23.
    {4, 28, 71, 23, GROUP_SIDEBAR_ADVISORS_EMPIRE, 0, CITY_ACTION_ADVISORS, 0},
    {123, 56, 71, 23, GROUP_SIDEBAR_ADVISORS_EMPIRE, 3, CITY_ACTION_EMPIRE, 0},
    // Overlays (repurposed collapse-sidebar slot). The arrow is the sidebar's
    // collapse-arrow graphic: GROUP_ARROW_MESSAGE_PROBLEMS id 0 (31x20,
    // right-pointing), matching the desktop sidebar's collapse/expand buttons.
    {153, 90, 31, 20, GROUP_ARROW_MESSAGE_PROBLEMS, 0, CITY_ACTION_OVERLAY, 0},
    // Build/overlay category grid, 3 columns x 4 rows.
    {189, 90, 39, 26, GROUP_SIDEBAR_BUTTONS, 0, CITY_ACTION_BUILD_HOUSING, BUILD_MENU_VACANT_HOUSE},
    {233, 90, 39, 26, GROUP_SIDEBAR_BUTTONS, 8, CITY_ACTION_BUILD_LAND, BUILD_MENU_CLEAR_LAND},
    {277, 90, 39, 26, GROUP_SIDEBAR_BUTTONS, 12, CITY_ACTION_BUILD_ROAD, BUILD_MENU_ROAD},
    {189, 121, 39, 26, GROUP_SIDEBAR_BUTTONS, 4, CITY_ACTION_BUILD_WATER, BUILD_MENU_WATER},
    {233, 121, 39, 26, GROUP_SIDEBAR_BUTTONS, 40, CITY_ACTION_BUILD_HEALTH, BUILD_MENU_HEALTH},
    {277, 121, 39, 26, GROUP_SIDEBAR_BUTTONS, 28, CITY_ACTION_BUILD_TEMPLE, BUILD_MENU_TEMPLES},
    {189, 152, 39, 26, GROUP_SIDEBAR_BUTTONS, 24, CITY_ACTION_BUILD_EDUCATION, BUILD_MENU_EDUCATION},
    {233, 152, 39, 26, GROUP_SIDEBAR_BUTTONS, 20, CITY_ACTION_BUILD_ENTERTAINMENT, BUILD_MENU_ENTERTAINMENT},
    {277, 152, 39, 26, GROUP_SIDEBAR_BUTTONS, 16, CITY_ACTION_BUILD_GOVERNMENT, BUILD_MENU_ADMINISTRATION},
    {189, 183, 39, 26, GROUP_SIDEBAR_BUTTONS, 44, CITY_ACTION_BUILD_ENGINEERING, BUILD_MENU_ENGINEERING},
    {233, 183, 39, 26, GROUP_SIDEBAR_BUTTONS, 36, CITY_ACTION_BUILD_SECURITY, BUILD_MENU_SECURITY},
    {277, 183, 39, 26, GROUP_SIDEBAR_BUTTONS, 32, CITY_ACTION_BUILD_INDUSTRY, BUILD_MENU_INDUSTRY},
    // Bottom row: cancel/undo, messages, cycle trouble spots. The cancel X
    // uses the short (39x22) sidebar-sheet variant (#1041), which fits the
    // slot exactly; the disabled variant is at #1044.
    {189, 214, 39, 22, GROUP_SIDEBAR_BUTTONS, 48, CITY_ACTION_CANCEL_UNDO, 0},
    {233, 214, 39, 22, GROUP_ARROW_MESSAGE_PROBLEMS, 18, CITY_ACTION_MESSAGES, 0},
    {277, 214, 39, 22, GROUP_ARROW_MESSAGE_PROBLEMS, 22, CITY_ACTION_GO_TO_PROBLEM, 0},
    // Rotate left / rotate right, below the minimap.
    {25, 214, 33, 22, GROUP_SIDEBAR_BRIEFING_ROTATE_BUTTONS, 6, CITY_ACTION_ROTATE_LEFT, 0},
    {126, 214, 33, 22, GROUP_SIDEBAR_BRIEFING_ROTATE_BUTTONS, 9, CITY_ACTION_ROTATE_RIGHT, 0}
};

#define CITY_BUTTON_COUNT ((int)(sizeof(city_buttons) / sizeof(city_buttons[0])))

// Mirrors the desktop sidebar's enable rules (widget/sidebar/city.c): build
// categories with no available buildings are dimmed, the messages button needs
// at least one message, go-to-problem needs a problem area, and cancel/undo is
// only live when there is something to cancel or undo. The rest are always on.
static int city_button_enabled(int i)
{
    switch (city_buttons[i].action) {
        case CITY_ACTION_MESSAGES:
            return city_message_count() > 0;
        case CITY_ACTION_GO_TO_PROBLEM:
            return city_message_problem_area_count() > 0;
        case CITY_ACTION_CANCEL_UNDO:
            return building_construction_type() != 0 || game_can_undo();
        case CITY_ACTION_BUILD_HOUSING:
        case CITY_ACTION_BUILD_LAND:
        case CITY_ACTION_BUILD_ROAD:
        case CITY_ACTION_BUILD_WATER:
        case CITY_ACTION_BUILD_HEALTH:
        case CITY_ACTION_BUILD_TEMPLE:
        case CITY_ACTION_BUILD_EDUCATION:
        case CITY_ACTION_BUILD_ENTERTAINMENT:
        case CITY_ACTION_BUILD_GOVERNMENT:
        case CITY_ACTION_BUILD_ENGINEERING:
        case CITY_ACTION_BUILD_SECURITY:
        case CITY_ACTION_BUILD_INDUSTRY:
            return building_menu_count_items(city_buttons[i].build_submenu) > 0;
        default:
            return 1;
    }
}

static int city_button_at(int x, int y)
{
    for (int i = 0; i < CITY_BUTTON_COUNT; i++) {
        if (!city_button_enabled(i)) {
            continue;
        }
        if (x >= city_buttons[i].x && x < city_buttons[i].x + city_buttons[i].width &&
            y >= city_buttons[i].y && y < city_buttons[i].y + city_buttons[i].height) {
            return i;
        }
    }
    return -1;
}

static int city_minimap_at(int x, int y)
{
    return x >= CITY_MINIMAP_X && x < CITY_MINIMAP_X + CITY_MINIMAP_WIDTH &&
        y >= CITY_MINIMAP_Y && y < CITY_MINIMAP_Y + CITY_MINIMAP_HEIGHT;
}

static void city_button_clicked(int index)
{
    sound_effect_play(SOUND_EFFECT_ICON);
    switch (city_buttons[index].action) {
        case CITY_ACTION_MISSION_BRIEFING:
            if (!scenario_is_custom()) {
                window_mission_briefing_show_review();
            }
            break;
        case CITY_ACTION_ROTATE_NORTH:
            game_orientation_rotate_north();
            window_invalidate();
            break;
        case CITY_ACTION_ROTATE_LEFT:
            game_orientation_rotate_left();
            window_invalidate();
            break;
        case CITY_ACTION_ROTATE_RIGHT:
            game_orientation_rotate_right();
            window_invalidate();
            break;
        case CITY_ACTION_OVERLAY:
            window_overlay_menu_show();
            break;
        case CITY_ACTION_ADVISORS:
            window_advisors_show_checked();
            break;
        case CITY_ACTION_EMPIRE:
            window_empire_show_checked();
            break;
        case CITY_ACTION_CANCEL_UNDO:
            // Cancel an active construction first; otherwise undo the last step.
            if (building_construction_type()) {
                building_construction_cancel();
                window_request_refresh();
            } else if (game_can_undo()) {
                window_build_menu_hide();
                game_undo_perform();
                window_invalidate();
            }
            break;
        case CITY_ACTION_MESSAGES:
            window_build_menu_hide();
            window_message_list_show();
            break;
        case CITY_ACTION_GO_TO_PROBLEM: {
            window_build_menu_hide();
            int grid_offset = city_message_next_problem_area_grid_offset();
            if (grid_offset) {
                city_view_go_to_grid_offset(grid_offset);
                window_city_show();
            } else {
                window_invalidate();
            }
            break;
        }
        default:
            window_build_menu_show(city_buttons[index].build_submenu);
            break;
    }
    widget_minimap_invalidate();
    render_pending = 1;
}

static void destroy_resources(void)
{
    if (texture) {
        SDL_DestroyTexture(texture);
        texture = NULL;
    }
    if (renderer) {
        SDL_DestroyRenderer(renderer);
        renderer = NULL;
    }
    if (window) {
        SDL_DestroyWindow(window);
        window = NULL;
    }
}

static int create_resources(void)
{
    if (window && renderer && texture) {
        return 1;
    }

    window = SDL_CreateWindow(
        "Julius bottom screen",
        SDL_WINDOWPOS_CENTERED_DISPLAY(1),
        SDL_WINDOWPOS_CENTERED_DISPLAY(1),
        N3DS_BOTTOM_WIDTH,
        N3DS_BOTTOM_HEIGHT,
        SDL_WINDOW_FULLSCREEN_DESKTOP);
    if (!window) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Unable to create bottom-screen window: %s", SDL_GetError());
        destroy_resources();
        return 0;
    }

    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Unable to create bottom-screen renderer: %s", SDL_GetError());
        destroy_resources();
        return 0;
    }

    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, N3DS_BOTTOM_WIDTH, N3DS_BOTTOM_HEIGHT);
    if (!texture) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Unable to create bottom-screen texture: %s", SDL_GetError());
        destroy_resources();
        return 0;
    }
    return 1;
}

static int button_at(int x, int y)
{
    for (int i = 0; i < MENU_BUTTON_COUNT; i++) {
        int top = MENU_BUTTON_Y + MENU_BUTTON_SPACING * i;
        if (x >= MENU_BUTTON_X && x < MENU_BUTTON_X + MENU_BUTTON_WIDTH &&
            y >= top && y < top + MENU_BUTTON_HEIGHT) {
            return i + 1;
        }
    }
    return 0;
}

static void draw_loading(void)
{
    text_draw_centered(loading_text, 32, 78, 256, FONT_NORMAL_PLAIN, COLOR_WHITE);
    large_label_draw(32, 112, MENU_BUTTON_WIDTH_BLOCKS, 0);

    int bar_x = 44;
    int bar_y = 119;
    int bar_width = MENU_BUTTON_WIDTH - 24;
    graphics_fill_rect(bar_x, bar_y, bar_width, 11, COLOR_TOOLTIP);
    graphics_fill_rect(bar_x, bar_y, bar_width * loading_progress / 100, 11, COLOR_FONT_YELLOW);
}

static void draw_quit_dialog(void)
{
    outer_panel_draw(0, 0, N3DS_BOTTOM_WIDTH / BLOCK_SIZE, N3DS_BOTTOM_HEIGHT / BLOCK_SIZE);
    lang_text_draw_centered(dialog_title_group, dialog_title_id, 16, 30, 288, FONT_LARGE_BLACK);
    lang_text_draw_centered(dialog_title_group, dialog_message_id, 32, 78, 256, FONT_NORMAL_BLACK);

    const int button_icon[] = {0, 4};
    for (int i = 0; i < 2; i++) {
        image_draw(image_group(GROUP_OK_CANCEL_SCROLL_BUTTONS) + button_icon[i],
            quit_button_x[i], QUIT_BUTTON_Y);
    }
}

// The minimap diamond slot cut into the backdrop: center in pixel-edge units
// (2x the pixel-grid center) and half-extent. The apexes are 2px wide — the
// boundary falls on pixel edges — so a pixel is inside the diamond when
// |2x+1 - 2*cx| + |2y+1 - 2*cy| <= 2*radius, using pixel centers in the same
// doubled coordinate system.
#define MINIMAP_CX (2 * CITY_MINIMAP_X + CITY_MINIMAP_WIDTH)
#define MINIMAP_CY (2 * CITY_MINIMAP_Y + CITY_MINIMAP_HEIGHT)
#define MINIMAP_RADIUS (CITY_MINIMAP_WIDTH)

// Restore the backdrop marble over the four corners of the minimap's bounding
// box that fall outside the diamond, so the map reads as a diamond on marble
// rather than a black rectangle.
static void mask_minimap_corners(void)
{
    for (int y = CITY_MINIMAP_Y; y < CITY_MINIMAP_Y + CITY_MINIMAP_HEIGHT; y++) {
        for (int x = CITY_MINIMAP_X; x < CITY_MINIMAP_X + CITY_MINIMAP_WIDTH; x++) {
            int dx = 2 * x + 1 - MINIMAP_CX;
            int dy = 2 * y + 1 - MINIMAP_CY;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (dx + dy > MINIMAP_RADIUS) {
                uint32_t c = BOTTOM_BACKDROP[y * BOTTOM_BACKDROP_WIDTH + x];
                if (c != BACKDROP_TRANSPARENT) {
                    *graphics_get_pixel(x, y) = c;
                }
            }
        }
    }
}

// The funds/date/population readouts that the desktop draws to the top menu;
// here they go over the dark pill panels baked into the backdrop.
#define FUNDS_PANEL_X 87
#define FUNDS_PANEL_Y 32
#define DATE_PANEL_X 207
#define DATE_PANEL_Y 32
#define POP_PANEL_X 207
#define POP_PANEL_Y 61

static void draw_city_values(void)
{
    int treasury = city_finance_treasury();
    color_t treasure_color = treasury < 0 ? COLOR_FONT_RED : COLOR_WHITE;
    int width = lang_text_draw_colored(6, 0, FUNDS_PANEL_X + 12, FUNDS_PANEL_Y,
        FONT_NORMAL_PLAIN, treasure_color);
    text_draw_number_colored(treasury, '@', " ", FUNDS_PANEL_X + 8 + width, FUNDS_PANEL_Y,
        FONT_NORMAL_PLAIN, treasure_color);

    width = lang_text_draw_colored(6, 1, POP_PANEL_X + 10, POP_PANEL_Y,
        FONT_NORMAL_PLAIN, COLOR_WHITE);
    text_draw_number_colored(city_population(), '@', " ", POP_PANEL_X + 6 + width, POP_PANEL_Y,
        FONT_NORMAL_PLAIN, COLOR_WHITE);

    lang_text_draw_month_year_max_width(game_time_month(), game_time_year(),
        DATE_PANEL_X + 8, DATE_PANEL_Y, 88, FONT_NORMAL_PLAIN, COLOR_FONT_YELLOW);
}

// Top menu bar labels: File / Options / Help / Advisors (lang groups 1-4),
// laid out like the desktop menu bar (10px base, spacing capped at 32) into
// the backdrop's transparent top strip. x_start/x_end cache the tap zones.
#define MENUBAR_COUNT 4
static const int menubar_text_groups[MENUBAR_COUNT] = {1, 2, 3, 4};
#define MENUBAR_TEXT_Y 6

static int menubar_x_start[MENUBAR_COUNT];
static int menubar_x_end[MENUBAR_COUNT];
static int menubar_text_x[MENUBAR_COUNT];
static int menubar_layout_pending = 1;

static void menubar_relayout(void)
{
    // Measure the labels, then divide the remaining space evenly between
    // them, including the leading and trailing caps (n+1 gaps). Each tap
    // zone spans its label plus half of the gap on either side. Done once
    // and cached; the labels are localized text drawn every frame, but the
    // measurement only needs to happen per language/session.
    int widths[MENUBAR_COUNT];
    int total = 0;
    for (int i = 0; i < MENUBAR_COUNT; i++) {
        widths[i] = lang_text_get_width(menubar_text_groups[i], 0, FONT_NORMAL_GREEN);
        total += widths[i];
    }
    int gap = (N3DS_BOTTOM_WIDTH - total) / (MENUBAR_COUNT + 1);
    int x = gap;
    for (int i = 0; i < MENUBAR_COUNT; i++) {
        menubar_text_x[i] = x;
        menubar_x_start[i] = x - gap / 2;
        if (menubar_x_start[i] < 0) {
            menubar_x_start[i] = 0;
        }
        menubar_x_end[i] = x + widths[i] + gap / 2;
        if (menubar_x_end[i] > N3DS_BOTTOM_WIDTH) {
            menubar_x_end[i] = N3DS_BOTTOM_WIDTH;
        }
        x += widths[i] + gap;
    }
    menubar_layout_pending = 0;
}

static void draw_menubar(void)
{
    // Tile the game's top-menu strip image across the backdrop's transparent
    // top cutout, like the desktop's refresh_background (black value panels
    // are already baked into the backdrop, so only the bar is needed).
    int image_base = image_group(GROUP_TOP_MENU);
    for (int x = 0; x < N3DS_BOTTOM_WIDTH; x += 24) {
        image_draw(image_base + (x / 24) % 8, x, 0);
    }
    if (menubar_layout_pending) {
        menubar_relayout();
    }
    for (int i = 0; i < MENUBAR_COUNT; i++) {
        lang_text_draw(menubar_text_groups[i], 0, menubar_text_x[i], MENUBAR_TEXT_Y,
            FONT_NORMAL_GREEN);
    }
}

static int menubar_at(int x, int y)
{
    for (int i = 0; i < MENUBAR_COUNT; i++) {
        // The end > start check doubles as an "already drawn" guard; it must
        // not require start > 0 since the first cell begins at x = 0.
        if (menubar_x_end[i] > menubar_x_start[i] &&
            x >= menubar_x_start[i] && x < menubar_x_end[i] &&
            y >= 0 && y < TOP_MENU_HEIGHT) {
            return i;
        }
    }
    return -1;
}

// ---- Bottom-screen dropdown menu ----------------------------------------
// Opened from the top-bar labels; the item list and handlers come from
// widget/top_menu.c, the list itself is drawn over the bottom screen.

// Maximum row height. 17px leaves an even 2px above and below a ~13px
// glyph, so the panel's top and bottom visual gaps match.
#define MENU_ITEM_HEIGHT 17

static int dropdown_item_count(int menu_id)
{
    int count = 0;
    int group = 0;
    int number = 0;
    while (widget_top_menu_item_info(menu_id, count, &group, &number)) {
        count++;
    }
    return count;
}

// Fills the dropdown geometry for menu_id. Metrics follow the desktop
// menu_draw: 20px-max rows (MENU_ITEM_HEIGHT), text starting at the panel top
// plus MENU_ROW_PAD, panel width = (widest item + 8) / block + 1 blocks
// (min 10), centered under the opening menu-bar label. Rows shrink if needed
// so the 12-item advisor list still fits on the 240px screen.
#define MENU_ROW_PAD 6
static void dropdown_geom(int menu_id, int *row_h, int *panel_px, int *panel_py,
    int *panel_pw, int *item_count)
{
    int count = dropdown_item_count(menu_id);
    int rh = (N3DS_BOTTOM_HEIGHT - TOP_MENU_HEIGHT - 2 * MENU_ROW_PAD) /
        (count > 0 ? count : 1);
    if (rh > MENU_ITEM_HEIGHT) {
        rh = MENU_ITEM_HEIGHT;
    }
    int max_text = 0;
    int group = 0;
    int number = 0;
    for (int i = 0; i < count; i++) {
        if (widget_top_menu_item_info(menu_id, i, &group, &number)) {
            int w = lang_text_get_width(group, number, FONT_NORMAL_BLACK);
            if (w > max_text) {
                max_text = w;
            }
        }
    }
    int blocks = (max_text + 8) / BLOCK_SIZE + 1;
    if (blocks < 10) {
        blocks = 10;
    }
    int pw = blocks * BLOCK_SIZE;
    if (pw > N3DS_BOTTOM_WIDTH) {
        pw = N3DS_BOTTOM_WIDTH;
    }
    // Center the panel under the menu-bar label that opened it, clamped to
    // the screen. The tap-zone midpoint is the label's center.
    int center = (menubar_x_start[menu_id - 1] + menubar_x_end[menu_id - 1]) / 2;
    int px = center - pw / 2;
    if (px < 0) {
        px = 0;
    }
    if (px + pw > N3DS_BOTTOM_WIDTH) {
        px = N3DS_BOTTOM_WIDTH - pw;
    }
    *row_h = rh;
    *panel_px = px;
    *panel_py = TOP_MENU_HEIGHT;
    *panel_pw = pw;
    *item_count = count;
}

static int dropdown_item_at(int menu_id, int x, int y)
{
    int row_h = 0;
    int px = 0;
    int py = 0;
    int pw = 0;
    int count = 0;
    dropdown_geom(menu_id, &row_h, &px, &py, &pw, &count);
    if (!count || x < px || x >= px + pw || y < py) {
        return -1;
    }
    // The top pad belongs to the first row's focus bar.
    int index = y < py + MENU_ROW_PAD ? 0 : (y - py - MENU_ROW_PAD) / row_h;
    return index < 0 || index >= count ? -1 : index;
}

static void draw_dropdown(int menu_id)
{
    int row_h = 0;
    int px = 0;
    int py = 0;
    int pw = 0;
    int count = 0;
    dropdown_geom(menu_id, &row_h, &px, &py, &pw, &count);
    if (!count) {
        return;
    }
    int content_h = 2 * MENU_ROW_PAD + count * row_h;

    // Drop shadow: darken the backdrop in a silhouette offset down-right of
    // the panel, then the panel covers everything but the offset edge.
    int shadow_off = 3;
    graphics_set_clip_rectangle(0, 0, N3DS_BOTTOM_WIDTH, N3DS_BOTTOM_HEIGHT);
    graphics_shade_rect(px + shadow_off, py + shadow_off, pw, content_h, 2);
    graphics_reset_clip_rectangle();

    // Panel clipped to the exact content height (pad + rows + pad) so the
    // top and bottom gaps stay at MENU_ROW_PAD despite block quantization;
    // rows start one pad below the panel top.
    graphics_set_clip_rectangle(px, py, pw, content_h);
    unbordered_panel_draw(px, py,
        (pw + BLOCK_SIZE - 1) / BLOCK_SIZE,
        (content_h + BLOCK_SIZE - 1) / BLOCK_SIZE);
    int y = py + MENU_ROW_PAD;
    // Text is centered in its row (2px above/below a ~13px glyph) so the
    // first and last items get equal visual padding against the panel edges.
    int text_y_off = (row_h - 13) / 2;
    for (int i = 0; i < count; i++, y += row_h) {
        int group = 0;
        int number = 0;
        if (!widget_top_menu_item_info(menu_id, i, &group, &number)) {
            break;
        }
        if (i + 1 == menu_focus_item) {
            // Desktop focus bar: starts 4px above the text and runs the row
            // height, so it hugs the glyph instead of ballooning to the full
            // padded row.
            graphics_fill_rect(px, y + text_y_off - 4, pw, row_h, COLOR_BLACK);
            lang_text_draw_colored(group, number, px + 8, y + text_y_off,
                FONT_NORMAL_PLAIN, COLOR_FONT_ORANGE);
        } else {
            lang_text_draw(group, number, px + 8, y + text_y_off, FONT_NORMAL_BLACK);
        }
    }
    graphics_reset_clip_rectangle();
}

static void draw_city_content(void)
{
    // The minimap widget draws 1:1 into this region of the (temporarily reused)
    // canvas; draw_content restores the top screen afterwards. It renders the
    // map as a diamond surrounded by black; we then mask the black corners back
    // to the marble backdrop so it sits as a diamond on the frame. Taps are
    // forwarded to widget_minimap_handle_mouse in the same coordinates.
    graphics_set_clip_rectangle(CITY_MINIMAP_X, CITY_MINIMAP_Y,
        CITY_MINIMAP_WIDTH, CITY_MINIMAP_HEIGHT);
    // force=1: the whole bottom screen is repainted from scratch on every
    // render, so the minimap widget must always redraw its pixels instead of
    // skipping when its cache/refresh state says "no change".
    widget_minimap_draw(CITY_MINIMAP_X, CITY_MINIMAP_Y,
        CITY_MINIMAP_WIDTH, CITY_MINIMAP_HEIGHT, 1);
    graphics_reset_clip_rectangle();
    mask_minimap_corners();

    draw_city_values();
    draw_menubar();

    for (int i = 0; i < CITY_BUTTON_COUNT; i++) {
        // Frame selection follows the desktop image_button convention:
        // +3 for disabled, +2 for the frame shown while the button is held
        // down (touch replaces the mouse-cursor hover frame, +1).
        int image_id = image_group(city_buttons[i].group) + city_buttons[i].image_id;
        if (!city_button_enabled(i)) {
            image_id += 3;
        } else if (pressed_button == i + 1) {
            // The touch handler encodes city buttons 1-based; 0 is "none".
            image_id += 2;
        }
        // The source icons are 20-26px tall; clip to the slot so the border
        // stays inside the backdrop cutout.
        graphics_set_clip_rectangle(city_buttons[i].x, city_buttons[i].y,
            city_buttons[i].width, city_buttons[i].height);
        image_draw(image_id, city_buttons[i].x, city_buttons[i].y);
        graphics_reset_clip_rectangle();

        // Message count badge over the messages button, like the sidebar.
        if (city_buttons[i].action == CITY_ACTION_MESSAGES) {
            int messages = city_message_count();
            if (messages > 0) {
                text_draw_number_centered_colored(messages, city_buttons[i].x,
                    city_buttons[i].y + city_buttons[i].height - 11,
                    city_buttons[i].width, FONT_SMALL_PLAIN, COLOR_BLACK);
                text_draw_number_centered_colored(messages, city_buttons[i].x - 1,
                    city_buttons[i].y + city_buttons[i].height - 12,
                    city_buttons[i].width, FONT_SMALL_PLAIN, COLOR_WHITE);
            }
        }
    }

    // The open dropdown draws last so it covers the backdrop's buttons.
    if (open_menu) {
        draw_dropdown(open_menu);
    }

    // (The speed readout moved to the date/speed panel in a later phase.)
}

static void draw_backdrop(void)
{
    for (int y = 0; y < BOTTOM_BACKDROP_HEIGHT; y++) {
        for (int x = 0; x < BOTTOM_BACKDROP_WIDTH; x++) {
            uint32_t c = BOTTOM_BACKDROP[y * BOTTOM_BACKDROP_WIDTH + x];
            if (c != BACKDROP_TRANSPARENT) {
                *graphics_get_pixel(x, y) = c;
            }
        }
    }
}

static void draw_content(void)
{
    graphics_reset_dialog();
    graphics_reset_clip_rectangle();
    graphics_save_to_buffer(0, 0, N3DS_BOTTOM_WIDTH, N3DS_BOTTOM_HEIGHT, saved_canvas);
    graphics_fill_rect(0, 0, N3DS_BOTTOM_WIDTH, N3DS_BOTTOM_HEIGHT, COLOR_BLACK);

    if (dialog_visible || city_visible) {
        // The marble backdrop is the in-game chrome; dialogs draw over it.
        draw_backdrop();
    }
    if (dialog_visible) {
        draw_quit_dialog();
    } else if (city_visible) {
        draw_city_content();
    } else if (menu_visible) {
        for (int i = 0; i < MENU_BUTTON_COUNT; i++) {
            int y = MENU_BUTTON_Y + MENU_BUTTON_SPACING * i;
            large_label_draw(MENU_BUTTON_X, y, MENU_BUTTON_WIDTH_BLOCKS,
                focused_button == i + 1 ? 1 : 0);
            lang_text_draw_centered(menu_labels[i].group, menu_labels[i].id,
                MENU_BUTTON_X, y + 7, MENU_BUTTON_WIDTH, FONT_NORMAL_GREEN);
        }
    } else if (loading_visible) {
        draw_loading();
    }

    int result = SDL_UpdateTexture(texture, NULL, graphics_canvas(),
        screen_width() * (int) sizeof(color_t));
    graphics_draw_from_buffer(0, 0, N3DS_BOTTOM_WIDTH, N3DS_BOTTOM_HEIGHT, saved_canvas);
    graphics_reset_clip_rectangle();
    graphics_reset_dialog();
    if (result != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Unable to update bottom-screen texture: %s", SDL_GetError());
        menu_visible = 0;
        menu_callback = NULL;
        render_pending = 0;
        return;
    }
}

void n3ds_bottom_screen_show_main_menu(n3ds_bottom_screen_menu_callback callback)
{
    if (!create_resources()) {
        menu_visible = 0;
        menu_callback = NULL;
        return;
    }
    menu_callback = callback;
    dialog_callback = NULL;
    menu_visible = 1;
    dialog_visible = 0;
    city_visible = 0;
    loading_visible = 0;
    focused_button = 0;
    pressed_button = 0;
    render_pending = 1;
}

int n3ds_bottom_screen_show_quit_dialog(
    int title_group, int title_id, int message_id, n3ds_bottom_screen_dialog_callback callback)
{
    if (!create_resources()) {
        dialog_visible = 0;
        dialog_callback = NULL;
        return 0;
    }
    menu_visible = 0;
    menu_callback = NULL;
    dialog_visible = 1;
    dialog_callback = callback;
    dialog_title_group = title_group;
    dialog_title_id = title_id;
    dialog_message_id = message_id;
    city_visible = 0;
    loading_visible = 0;
    focused_button = 0;
    pressed_button = 0;
    render_pending = 1;
    return 1;
}

void n3ds_bottom_screen_hide_quit_dialog(void)
{
    if (dialog_visible) {
        dialog_visible = 0;
        dialog_callback = NULL;
        focused_button = 0;
        pressed_button = 0;
        render_pending = texture != NULL;
    }
}

void n3ds_bottom_screen_show_graphics_loading(void)
{
    if (!create_resources()) {
        loading_visible = 0;
        return;
    }
    menu_visible = 0;
    menu_callback = NULL;
    dialog_visible = 0;
    dialog_callback = NULL;
    city_visible = 0;
    loading_visible = 1;
    loading_progress = 0;
    render_pending = 1;
}

void n3ds_bottom_screen_set_graphics_progress(int progress)
{
    if (!loading_visible) {
        return;
    }
    int new_progress = SDL_clamp(progress, 0, 100);
    if (new_progress == loading_progress) {
        return;
    }
    loading_progress = new_progress;
    if (loading_progress == 100) {
        render_pending = 1;
        return;
    }
    SDL_Rect bar_background = { 44, 119, MENU_BUTTON_WIDTH - 24, 11 };
    SDL_Rect bar_fill = {
        bar_background.x,
        bar_background.y,
        bar_background.w * loading_progress / 100,
        bar_background.h
    };
    if (SDL_RenderClear(renderer) != 0 || SDL_RenderCopy(renderer, texture, NULL, NULL) != 0 ||
        SDL_SetRenderDrawColor(renderer, 66, 66, 66, 255) != 0 ||
        SDL_RenderFillRect(renderer, &bar_background) != 0 ||
        (bar_fill.w > 0 && (SDL_SetRenderDrawColor(renderer, 231, 231, 90, 255) != 0 ||
            SDL_RenderFillRect(renderer, &bar_fill) != 0))) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Unable to update graphics loading progress: %s", SDL_GetError());
        loading_visible = 0;
        render_pending = 0;
        return;
    }
    SDL_RenderPresent(renderer);
    render_pending = 0;
}

void n3ds_bottom_screen_hide_graphics_loading(void)
{
    if (loading_visible) {
        loading_visible = 0;
        render_pending = texture != NULL;
    }
}

void n3ds_bottom_screen_hide_main_menu(void)
{
    if (menu_visible) {
        menu_visible = 0;
        menu_callback = NULL;
        focused_button = 0;
        pressed_button = 0;
        render_pending = texture != NULL;
    }
}

int n3ds_bottom_screen_main_menu_active(void)
{
    return menu_visible;
}

void n3ds_bottom_screen_show_city(void)
{
    if (!city_visible) {
        city_visible = 1;
        // Refresh top-menu item text (e.g. the autosave toggle label).
        widget_top_menu_init();
        render_pending = 1;
    }
}

void n3ds_bottom_screen_hide_city(void)
{
    if (city_visible) {
        city_visible = 0;
        open_menu = 0;
        menu_focus_item = 0;
        pressed_menu_item = 0;
        render_pending = texture != NULL;
    }
}

int n3ds_bottom_screen_city_active(void)
{
    return city_visible;
}

int n3ds_bottom_screen_owns_window_id(Uint32 window_id)
{
    return window && SDL_GetWindowID(window) == window_id;
}

// Handles a tap on the bottom-screen minimap. The widget drew 1:1 at
// (CITY_MINIMAP_X, CITY_MINIMAP_Y), so the tap coordinates can be forwarded
// directly to the minimap's own mouse handler.
static void handle_city_minimap_tap(int x, int y)
{
    mouse tap;
    memset(&tap, 0, sizeof(tap));
    tap.x = x;
    tap.y = y;
    tap.left.went_down = 1;
    tap.is_touch = 1;
    tap.is_bottom_screen = 1;
    if (widget_minimap_handle_mouse(&tap)) {
        widget_minimap_invalidate();
        window_invalidate();
    }
}

// Activates the open dropdown's visible item (or closes it), resetting state.
static void close_open_menu(int visible_item)
{
    int menu = open_menu;
    open_menu = 0;
    menu_focus_item = 0;
    pressed_menu_item = 0;
    render_pending = 1;
    if (visible_item >= 0) {
        sound_effect_play(SOUND_EFFECT_ICON);
        widget_top_menu_item_activate(menu, visible_item);
    }
}

int n3ds_bottom_screen_handle_touch(const SDL_TouchFingerEvent *event, Uint32 event_type)
{
    if (city_visible) {
        // In city mode the top screen keeps the stylus for map interaction, so
        // only bottom-screen touches are consumed here.
        if (event->touchId != 1) {
            return 0;
        }
    } else if ((!menu_visible && !dialog_visible) || !event) {
        return 0;
    }

    int x = (int) (event->x * N3DS_BOTTOM_WIDTH);
    int y = (int) (event->y * N3DS_BOTTOM_HEIGHT);
    int button = 0;
    int in_bounds = x >= 0 && x < N3DS_BOTTOM_WIDTH && y >= 0 && y < N3DS_BOTTOM_HEIGHT;

    if (city_visible && open_menu) {
        // The dropdown is modal on the bottom screen. The item is chosen at
        // press time (motion updates the highlight; the driver resets touch
        // coordinates on release, so release positions are not trusted).
        if (event_type == SDL_FINGERDOWN) {
            int item = dropdown_item_at(open_menu, x, y);
            if (item < 0) {
                close_open_menu(-1); // tap outside the list dismisses it
            } else {
                pressed_menu_item = item + 1;
                menu_focus_item = item + 1;
                render_pending = 1;
            }
            return 1;
        }
        if (event_type == SDL_FINGERMOTION) {
            menu_focus_item = dropdown_item_at(open_menu, x, y) + 1;
            render_pending = 1;
            return 1;
        }
        if (event_type == SDL_FINGERUP) {
            close_open_menu(menu_focus_item > 0 ? menu_focus_item - 1 : -1);
            return 1;
        }
        return 1;
    }

    if (in_bounds) {
        if (dialog_visible) {
            button = quit_dialog_button_at(x, y);
        } else if (city_visible) {
            // City buttons are 1-based here: 0 means "no button", matching
            // the menu/dialog conventions below. The review-assignment
            // button is index 0 in the table.
            int index = city_button_at(x, y);
            button = index >= 0 ? index + 1 : 0;
        } else {
            button = button_at(x, y);
        }
    }

    if (event_type == SDL_FINGERDOWN) {
        pressed_button = button;
        focused_button = button;
        minimap_drag = city_visible && button == 0 && city_minimap_at(x, y);
        // Top-menu bar taps are tracked separately; the strip sits above all
        // other city controls, so it never conflicts with them.
        pressed_menubar = city_visible && !minimap_drag && y < TOP_MENU_HEIGHT
            ? menubar_at(x, y) + 1
            : 0;
        minimap_last_x = x;
        minimap_last_y = y;
        render_pending = 1;
    } else if (event_type == SDL_FINGERMOTION) {
        if (minimap_drag) {
            // Dragging across the diamond jumps the camera continuously.
            minimap_last_x = x;
            minimap_last_y = y;
            handle_city_minimap_tap(x, y);
            render_pending = 1;
            return 1;
        }
        int new_focus = pressed_button || pressed_button == -1 ? button : 0;
        if (focused_button != new_focus) {
            focused_button = new_focus;
            render_pending = 1;
        }
    } else if (event_type == SDL_FINGERUP) {
        // The N3DS SDL driver sends touch-up after resetting its coordinates.
        int had_press = pressed_button || pressed_button == -1;
        int activate_button = had_press && focused_button == pressed_button ? pressed_button : 0;
        int was_drag = minimap_drag;
        int menubar = pressed_menubar;
        pressed_button = 0;
        focused_button = 0;
        minimap_drag = 0;
        pressed_menubar = 0;
        render_pending = 1;
        if (menu_callback && activate_button > 0) {
            menu_callback(activate_button, 0);
        } else if (dialog_visible && dialog_callback && activate_button > 0) {
            sound_effect_play(SOUND_EFFECT_ICON);
            dialog_callback(activate_button == 1);
        } else if (city_visible && in_bounds) {
            if (activate_button > 0) {
                city_button_clicked(activate_button - 1);
            } else if (menubar > 0) {
                // Open the dropdown on the bottom screen, below its label.
                sound_effect_play(SOUND_EFFECT_ICON);
                open_menu = menubar;
                menu_focus_item = 0;
            } else if (was_drag) {
                // Apply the last known position: a plain tap produces no
                // motion events, and the driver resets coordinates on
                // touch-up. Re-applying an already-applied drag position is
                // a harmless no-op.
                handle_city_minimap_tap(minimap_last_x, minimap_last_y);
            } else if (city_minimap_at(x, y)) {
                handle_city_minimap_tap(x, y);
            }
        }
    }
    return 1;
}

void n3ds_bottom_screen_render(void)
{
    if (!texture || !renderer || !render_pending) {
        return;
    }

    draw_content();
    if (!render_pending) {
        return;
    }
    if (SDL_RenderClear(renderer) != 0 || SDL_RenderCopy(renderer, texture, NULL, NULL) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Unable to draw bottom screen: %s", SDL_GetError());
        menu_visible = 0;
        menu_callback = NULL;
        render_pending = 0;
        return;
    }
    SDL_RenderPresent(renderer);
    render_pending = 0;
}

void n3ds_bottom_screen_shutdown(void)
{
    destroy_resources();
    menu_callback = NULL;
    dialog_callback = NULL;
    menu_visible = 0;
    dialog_visible = 0;
    city_visible = 0;
    loading_visible = 0;
    loading_progress = 0;
    render_pending = 0;
    focused_button = 0;
    pressed_button = 0;
    minimap_drag = 0;
    pressed_menubar = 0;
}

#endif // __3DS__
