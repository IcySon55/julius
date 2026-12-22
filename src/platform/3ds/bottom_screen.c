#include "bottom_screen.h"

#ifdef __3DS__

#include "building/construction.h"
#include "building/menu.h"
#include "building/model.h"
#include "city/constants.h"
#include "city/finance.h"
#include "city/message.h"
#include "city/population.h"
#include "city/view.h"
#include "core/dir.h"
#include "core/encoding.h"
#include "core/file.h"
#include "core/image_group.h"
#include "core/lang.h"
#include "core/locale.h"
#include "core/string.h"
#include "core/time.h"
#include "figure/formation.h"
#include "game/file.h"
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
#include "graphics/rich_text.h"
#include "graphics/screen.h"
#include "graphics/scrollbar.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "input/keyboard.h"
#include "input/mouse.h"
#include "platform/3ds/3ds.h"
#include "platform/3ds/bottom_screen_backdrop.h"
#include "platform/3ds/overlay_button_normal.h"
#include "platform/3ds/overlay_button_pressed.h"
#include "platform/3ds/bottom_screen_backdrop_build_menu.h"
#include "map/property.h"
#include "scenario/property.h"
#include "sound/effect.h"
#include "translation/translation.h"
#include "widget/city.h"
#include "widget/minimap.h"
#include "widget/top_menu.h"
#include "window/build_menu.h"
#include "window/city.h"
#include "window/file_dialog.h"
#include "window/message_dialog.h"
#include "window/message_list.h"
#include "window/mission_briefing.h"
#include "window/overlay_menu.h"
#include "window/advisors.h"
#include "window/empire.h"

#include <limits.h>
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

// Bottom strip of the message list and the city message dialog. Declared here
// because the shared dialog hit-testing above needs it too.
#define MSG_BTN_Y 204
#define MSG_HELP_X 11
#define MSG_CLOSE_X 283
// Message-list panel geometry, shared with the city message dialog so its
// sunken text area and scrollbar line up exactly with the list (the dialog
// usually opens from it). Panel starts one pixel in from the frame (x=9) and
// its right edge meets the scrollbar at x=271; 262px is not a whole tile count,
// so the panel is drawn one tile wide and clipped.
#define MSG_PANEL_X 9
#define MSG_PANEL_Y 36
#define MSG_PANEL_W 262
#define MSG_PANEL_RIGHT (MSG_PANEL_X + MSG_PANEL_W)
#define MSG_SCROLL_X 271
#define MSG_PANEL_BLOCKS 10
// City dialog bottom-row placement: the advisor button bitmap is 28x28 and
// sits 11px from the left and bottom edges; the 24x24 close icon lines up
// with it (1px above the list's shared button row).
#define MSG_DLG_ADVISOR_Y (N3DS_BOTTOM_HEIGHT - 11 - 28)
#define MSG_DLG_CLOSE_Y (MSG_BTN_Y - 1)

// In-game bottom-screen layout: minimap on the left, control buttons on the right.
// The minimap lives in the large diamond slot cut into the backdrop (apex at the
// top/bottom, full width at the vertical center); its bounding box is this rect.
#define CITY_MINIMAP_X 2
#define CITY_MINIMAP_Y 49
#define CITY_MINIMAP_WIDTH 184
#define CITY_MINIMAP_HEIGHT 184

// The engine's keyed transparency sentinel (see graphics/image.c). Backdrop
// pixels equal to this are cutouts and are left as-is (the black fill below).
#define BACKDROP_TRANSPARENT 0xf700ff

// Bottom-screen dialogs have narrow title bars: the black font, as in the
// dialog titles of the desktop windows this replaces.
static void bottom_title_draw(int group, int id, int y)
{
    lang_text_draw_centered(group, id, 16, y, 288, FONT_NORMAL_BLACK);
}

static void bottom_title_text_draw(const uint8_t *str, int y)
{
    text_draw_centered(str, 16, y, 288, FONT_NORMAL_BLACK, 0);
}

// The city message dialog's title always uses the smaller font at the file
// dialog's title position, which fits every alert title on the narrow bar.
static void bottom_message_title_draw(const uint8_t *str)
{
    text_draw_centered(str, 16, 16, 288, FONT_NORMAL_BLACK, 0);
}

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
// The bottom UI is painted onto the engine canvas (the top screen's buffer),
// starting at its top-left corner, and draw_content() saves/restores the area
// it touches. Drawing may legitimately overflow the bottom screen's bounds by
// a tile or so (e.g. the menubar strip's last 24px tile at x=312), and such a
// spill lands on top-screen pixels the save/restore would otherwise miss,
// leaving a fragment of bottom-screen UI on the map. The saved band is wider
// than the bottom screen to sweep those spills away too.
#define SAVED_CANVAS_MARGIN 160
#define SAVED_CANVAS_WIDTH (N3DS_BOTTOM_WIDTH + SAVED_CANVAS_MARGIN)
static color_t saved_canvas[SAVED_CANVAS_WIDTH * N3DS_BOTTOM_HEIGHT];
static int menu_visible;
static int dialog_visible;
static int city_visible;
static int loading_visible;
static int loading_progress;
static int dialog_title_group;
static int dialog_title_id;
static int dialog_body_group;
static int dialog_body_id;
// Text-dialog mode: arbitrary strings instead of language-group ids, drawn
// with a single OK button (used by the plain message dialog).
static int dialog_text_mode;
static const uint8_t *dialog_title_text;
static const uint8_t *dialog_body_text;
static const uint8_t *dialog_extra_text;
// City message dialog mode: drawn like the message list (advisor/help button
// bottom left, close button bottom right) instead of the quit dialog's
// centered OK.
static int dialog_message_mode;
static int dialog_advisor;
static int dialog_month;
static int dialog_year;
// The message's identity and parameters (the desktop dialog's data.text_id
// and player_message.param1/param2). They decide whether the "go to problem"
// bell shows, and stay with the original message when a rich-text link is
// followed, like on desktop.
static int dialog_msg_text_id;
static int dialog_msg_param1;
static int dialog_msg_param2;
static int render_pending;
// Camera position at the last bottom-screen render. Scrolling the city view
// (mouse edge, second analog stick, drag) moves the camera without touching
// the UI, which would leave the minimap's viewport rectangle stale — a
// changed camera re-arms the render instead.
static int minimap_camera_x = INT_MIN;
static int minimap_camera_y = INT_MIN;
static int focused_button;
static int pressed_button;
// Last press/motion position; the driver zeroes coordinates on touch-up, so
// release-position checks use these.
static int touch_last_x;
static int touch_last_y;
static int minimap_drag;
static int minimap_last_x;
static int minimap_last_y;
static int pressed_menubar;
static int open_menu;           // 0 = closed, else 1..4 (File..Advisors)
static int menu_focus_item;     // 1-based visible item under the finger
static int pressed_menu_item;
// In-game build menu overlay: tapping a build category opens the selectable
// item list on the bottom screen's left panel instead of the desktop sidebar
// window. Rows use the extracted build-menu row tile (desktop label_draw's
// type-2 row) tiled across the panel; the item logic mirrors
// window/build_menu.c's button_menu_item so both entry points behave the same.
// The private SUBMENU_NONE equivalent: no build menu open.
#define BUILD_MENU_SUBMENU_NONE -1

#define BUILD_MENU_ROW_X 3
#define BUILD_MENU_ROW_Y 75
#define BUILD_MENU_ROW_PITCH 20
// The 16px game tile width (GROUP_PANEL_BUTTON +40..48); the row is 182px.
#define BUILD_MENU_TILE_WIDTH 16
#define BUILD_MENU_ROW_WIDTH 182
// The list spans the same vertical area the desktop's 8-item menu occupies
// (8 rows at the 20px pitch from BUILD_MENU_ROW_Y to just above the bottom
// frame); shorter lists add even padding around their rows within it.
#define BUILD_MENU_AREA_HEIGHT (8 * BUILD_MENU_ROW_PITCH)

static int build_menu_open;
static build_menu_group build_menu_submenu;
static int build_menu_num_items;
// Row highlighted with the pressed (orange) row graphics under a held finger
// (-1 = none). This is the menu's own state — it must NOT share the global
// pressed_button encoding, whose 1-based city-button ids coincidentally match
// row+1 and would render unrelated city buttons pressed.
static int build_menu_pressed_row;

// The rows carry an even gap before the first one (top pad), between each
// pair, and trailing at the bottom: the slack left over from packing the
// rows at their pitch into BUILD_MENU_AREA_HEIGHT is split over
// num_items + 1 gaps. (7 items: (160 - 7*20) / 8 = 2.5px of pad; 8 items
// pack flush with no pad.) Both the draw and the hit-test go through these
// so taps land on the row they see.
static int build_menu_row_pad(void)
{
    if (build_menu_num_items < 1) {
        return 0;
    }
    return (BUILD_MENU_AREA_HEIGHT - build_menu_num_items * BUILD_MENU_ROW_PITCH) /
        (build_menu_num_items + 1);
}

static int build_menu_row_stride(void)
{
    return BUILD_MENU_ROW_PITCH + build_menu_row_pad();
}

static void build_menu_close(void)
{
    build_menu_open = 0;
    build_menu_submenu = BUILD_MENU_SUBMENU_NONE;
    build_menu_pressed_row = -1;
}

static int build_menu_item_type(int row_index)
{
    int item = -1;
    for (int i = 0; i <= row_index; i++) {
        item = building_menu_next_index(build_menu_submenu, item);
    }
    return building_menu_type(build_menu_submenu, item);
}

// Returns 1 when the tapped item was a submenu entry that replaced the list
// (farms, temples, forts, ...), mirroring window/build_menu.c.
static int build_menu_select_submenu(building_type type, build_menu_group *out_submenu)
{
    *out_submenu = build_menu_submenu;
    switch (type) {
        case BUILDING_MENU_FARMS:
            *out_submenu = BUILD_MENU_FARMS;
            break;
        case BUILDING_MENU_RAW_MATERIALS:
            *out_submenu = BUILD_MENU_RAW_MATERIALS;
            break;
        case BUILDING_MENU_WORKSHOPS:
            *out_submenu = BUILD_MENU_WORKSHOPS;
            break;
        case BUILDING_MENU_SMALL_TEMPLES:
            *out_submenu = BUILD_MENU_SMALL_TEMPLES;
            break;
        case BUILDING_MENU_LARGE_TEMPLES:
            *out_submenu = BUILD_MENU_LARGE_TEMPLES;
            break;
        case BUILDING_FORT:
            *out_submenu = BUILD_MENU_FORTS;
            break;
        default:
            return 0;
    }
    return *out_submenu != build_menu_submenu;
}

static void build_menu_open_submenu(build_menu_group submenu)
{
    build_menu_open = 1;
    build_menu_submenu = submenu;
    build_menu_num_items = building_menu_count_items(submenu);
    build_menu_pressed_row = -1;
    // Single-item categories (vacant lot, clear land, road) select their
    // building right away, same as the desktop window's init().
    if (submenu == BUILD_MENU_VACANT_HOUSE || submenu == BUILD_MENU_CLEAR_LAND ||
        submenu == BUILD_MENU_ROAD) {
        building_construction_set_type(build_menu_item_type(0));
        build_menu_close();
    }
    widget_minimap_invalidate();
}

static int message_list_visible;
// Set when the message dialog was opened from the bottom-screen list, so
// closing the dialog returns to the list (see n3ds_bottom_screen_show_city).
static int message_list_reopen;
static int message_list_scroll;      // first visible message index
static int message_list_drag_start;  // finger y when the scroll drag began
static int message_list_drag_scroll; // scroll position when the drag began
static int message_list_drag_moved;
static int message_list_pressed_row; // row highlighted under the finger
static int message_list_pressed_button; // 1 = help, 2 = close held under the finger
static int message_list_down_x;
static int message_list_down_y;
// File dialog (load/save/delete saved games), modal like the message list.
#define FD_NOT_EXIST_TIMEOUT 500
// Rows use the scaled FONT_MEDIUM_GREEN (89% width, full height, ~11px tall)
// so more characters fit per line; the list scrolls vertically, so only width
// needed squeezing.
// The list panel is still a whole number of 16px blocks (FD_PANEL_BLOCKS), so
// the row height (FD_ROW_H) is decoupled from the block size. 9 rows at a
// 13px pitch leave the ~11px glyphs a little breathing room within the panel.
#define FD_ROWS 9
#define FD_ROW_H 13
// Gap between the panel's top bevel and the first row; the clip covers the
// pad plus all rows so the last entry's glyphs (and their +1px highlight)
// are not cut off at the bottom.
#define FD_LIST_PAD 6
#define FD_PANEL_BLOCKS 8
#define FD_LIST_Y 64
#define FD_PANEL_X 9
#define FD_PANEL_W 262
#define FD_NAME_Y 30
#define FD_NAME_H 32

static int file_dialog_visible;
static int fd_opened_from_menu;   // opened over the main menu, not the city
static int fd_type;                       // file_dialog_type of the open dialog
static uint8_t fd_typed[FILE_NAME_MAX];   // system-encoding name buffer
static uint8_t fd_prev_seen[FILE_NAME_MAX];
static char fd_selected[FILE_NAME_MAX];   // UTF-8 selected filename
static char fd_last_file[FILE_NAME_MAX];  // last-used filename, persists across opens
static const dir_listing *fd_list;
static int fd_scroll;
static time_millis fd_msg_time;
static int fd_pressed_row;
// Press feedback for animation: fd_pressed_button 1 = OK, 2 = Cancel;
// fd_pressed_arrow -1 = scroll up, +1 = scroll down.
static int fd_pressed_button;
static int fd_pressed_arrow;
// Set when the name field was tapped: the capture is prepared but the system
// keyboard is only launched from the render pass once the dialog has been
// redrawn (the new-career dialog's deferred-capture pattern). Opening the
// modal keyboard directly from the touch handler made the keyboard miss the
// pre-filled text on a freshly drawn dialog.
static int fd_keyboard_pending;
static int fd_down_x;
static int fd_down_y;
static int fd_drag_start;
static int fd_drag_scroll;
static int fd_drag_moved;
// The scrollbar runs the full height of the sunken list panel it belongs to
// (FD_PANEL_BLOCKS 16px blocks = 128px), not just the FD_ROWS*FD_ROW_H (117px)
// strip of rows inside it.
static scrollbar_type fd_scrollbar = {271, FD_LIST_Y, FD_PANEL_BLOCKS * BLOCK_SIZE, 0, FD_ROWS, 0, 0};
// Note: FD_ROWS*FD_ROW_H (117) is the visible list height in pixels; the
// sunken panel behind it is FD_PANEL_BLOCKS (8) 16px blocks = 128px, which
// covers it.
static const uint8_t loading_text[] = "Loading...";
static const int quit_button_x[] = {60, 220};

// The advisor icon at the bottom-left of the city message dialog. The advisor
// ids mirror get_advisor_button() in window/message_dialog.c; a message with no
// advisor falls back to the help icon, as on the desktop.
static int message_dialog_advisor_image_id(int advisor)
{
    switch (advisor) {
        case MESSAGE_ADVISOR_LABOR:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 0;
        case MESSAGE_ADVISOR_TRADE:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 12;
        case MESSAGE_ADVISOR_POPULATION:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 15;
        case MESSAGE_ADVISOR_IMPERIAL:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 6;
        case MESSAGE_ADVISOR_MILITARY:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 3;
        case MESSAGE_ADVISOR_HEALTH:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 18;
        case MESSAGE_ADVISOR_RELIGION:
            return image_group(GROUP_MESSAGE_ADVISOR_BUTTONS) + 27;
        default:
            return image_group(GROUP_CONTEXT_ICONS);
    }
}

// Taps on the bottom strip of the city message dialog, positioned like the
// message list's: advisor/help at the left, close at the right.
static int message_dialog_advisor_at(int x, int y)
{
    return x >= MSG_HELP_X && x < MSG_HELP_X + 28 &&
        y >= MSG_DLG_ADVISOR_Y - 2 && y < MSG_DLG_ADVISOR_Y + 31;
}

static int message_dialog_close_at(int x, int y)
{
    return x >= MSG_CLOSE_X && x < MSG_CLOSE_X + 24 &&
        y >= MSG_DLG_CLOSE_Y - 2 && y < MSG_DLG_CLOSE_Y + 26;
}

// Defined with the message-dialog geometry further down.
static int message_dialog_bell_at(int x, int y);

static int quit_dialog_button_at(int x, int y)
{
    if (dialog_message_mode) {
        // Message-list styling: the advisor button is bottom-left and the
        // close button bottom-right, so there is no "tap anywhere" dismissal.
        if (message_dialog_advisor_at(x, y)) {
            return 1;
        }
        if (message_dialog_close_at(x, y)) {
            return 2;
        }
        if (message_dialog_bell_at(x, y)) {
            return 3;
        }
        return 0;
    }
    if (dialog_text_mode) {
        // Single OK button; a tap anywhere else dismisses the dialog too.
        int bx = (N3DS_BOTTOM_WIDTH - 39) / 2;
        if (x >= bx && x < bx + 39 && y >= QUIT_BUTTON_Y &&
            y < QUIT_BUTTON_Y + QUIT_BUTTON_HEIGHT) {
            return 1;
        }
        return 2;
    }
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
    // Left column: review assignment (scroll) and point view north, moved
    // up with the new backdrop's slots above the minimap's top corner.
    {4, 46, 33, 22, GROUP_SIDEBAR_BRIEFING_ROTATE_BUTTONS, 0, CITY_ACTION_MISSION_BRIEFING, 0},
    {4, 73, 33, 22, GROUP_SIDEBAR_BRIEFING_ROTATE_BUTTONS, 3, CITY_ACTION_ROTATE_NORTH, 0},
    // Advisors and empire map, matching the desktop sidebar's top buttons
    // (sidebar_advisors_empire group: id 0 advisor, id 3 empire), 71x23.
    // Side by side on the backdrop's top-right row, left of the overlay slot.
    {169, 46, 71, 23, GROUP_SIDEBAR_ADVISORS_EMPIRE, 0, CITY_ACTION_ADVISORS, 0},
    {245, 46, 71, 23, GROUP_SIDEBAR_ADVISORS_EMPIRE, 3, CITY_ACTION_EMPIRE, 0},
    // Overlays: custom 127x11 marble button (overlay_button_*.h, drawn
    // outside the generic image_group path) with the overlay label on top.
    // Group/image id are unused for this entry.
    {189, 74, 127, 11, 0, 0, CITY_ACTION_OVERLAY, 0},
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

// The open build menu covers the minimap area with its list panel, so the
// buttons that sit on the minimap (point north, rotate left/right) are
// hidden and inert while it is up — their taps would land on the list
// panel. The review-assignment button stays visible and active; it is not in
// the way of the panel.
static int city_button_hidden_by_build_menu(int i)
{
    return build_menu_open &&
        (city_buttons[i].action == CITY_ACTION_ROTATE_NORTH ||
         city_buttons[i].action == CITY_ACTION_ROTATE_LEFT ||
         city_buttons[i].action == CITY_ACTION_ROTATE_RIGHT);
}

// The 3x4 grid entries are build categories: the button whose category menu
// is open draws its pressed frame while the list is up.
static int city_button_is_build_category(int i)
{
    switch (city_buttons[i].action) {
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
            return 1;
        default:
            return 0;
    }
}

// The grid category a submenu belongs to, so the category button stays
// pressed while one of its submenus (farms, temples, forts, ...) is open.
static build_menu_group build_menu_parent(int submenu)
{
    switch (submenu) {
        case BUILD_MENU_FARMS:
        case BUILD_MENU_RAW_MATERIALS:
        case BUILD_MENU_WORKSHOPS:
            return BUILD_MENU_INDUSTRY;
        case BUILD_MENU_SMALL_TEMPLES:
        case BUILD_MENU_LARGE_TEMPLES:
            return BUILD_MENU_TEMPLES;
        case BUILD_MENU_FORTS:
            return BUILD_MENU_SECURITY;
        default:
            return submenu;
    }
}

static int city_button_at(int x, int y)
{
    for (int i = 0; i < CITY_BUTTON_COUNT; i++) {
        if (!city_button_enabled(i) || city_button_hidden_by_build_menu(i)) {
            continue;
        }
        if (x >= city_buttons[i].x && x < city_buttons[i].x + city_buttons[i].width &&
            y >= city_buttons[i].y && y < city_buttons[i].y + city_buttons[i].height) {
            return i;
        }
    }
    return -1;
}

// Tap on a build-menu row: select the building, mirroring the desktop
// window's button_menu_item. Submenu entries (farms, temples, ...) replace
// the visible list in place; a plain item arms the tool and closes the menu.
static void build_menu_row_clicked(int row)
{
    building_type type = build_menu_item_type(row);
    if (!type) {
        return;
    }
    widget_city_clear_current_tile();
    build_menu_group new_submenu;
    int replaces = build_menu_select_submenu(type, &new_submenu);
    building_construction_set_type(type);
    if (replaces) {
        build_menu_submenu = new_submenu;
        build_menu_num_items = building_menu_count_items(new_submenu);
        building_construction_clear_type();
    } else {
        build_menu_close();
    }
    render_pending = 1;
}

// Row index under a touch, or -1 when outside the list rows.
static int build_menu_row_at(int x, int y)
{
    if (!build_menu_open) {
        return -1;
    }
    if (x < BUILD_MENU_ROW_X || x >= BUILD_MENU_ROW_X + BUILD_MENU_ROW_WIDTH) {
        return -1;
    }
    int pad = build_menu_row_pad();
    int stride = build_menu_row_stride();
    if (y < BUILD_MENU_ROW_Y || y >= BUILD_MENU_ROW_Y + stride * build_menu_num_items + pad) {
        return -1;
    }
    int row = (y - BUILD_MENU_ROW_Y - pad) / stride;
    if (row < 0) {
        // Inside the top pad: belongs to the first row.
        row = 0;
    }
    if (row >= build_menu_num_items) {
        return -1;
    }
    // The tap rule requires releasing on the row itself: the gaps between
    // rows (the padding beyond the 20px-tall row graphic) are dead zones,
    // not part of the nearest row.
    if (y - BUILD_MENU_ROW_Y - pad - stride * row >= BUILD_MENU_ROW_PITCH) {
        return -1;
    }
    return row;
}

static int city_minimap_at(int x, int y)
{
    return x >= CITY_MINIMAP_X && x < CITY_MINIMAP_X + CITY_MINIMAP_WIDTH &&
        y >= CITY_MINIMAP_Y && y < CITY_MINIMAP_Y + CITY_MINIMAP_HEIGHT;
}

static void city_button_clicked(int index)
{
    sound_effect_play(SOUND_EFFECT_ICON);
    // Like the desktop, where pushing any window over the build menu drops
    // it: only the build category buttons keep the menu open (and toggle it);
    // every other action dismisses it first.
    if (!city_button_is_build_category(index)) {
        build_menu_close();
    }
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
            n3ds_bottom_screen_show_message_list();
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
            // Build categories: open the bottom-screen build menu overlay
            // (single-item categories select their building directly, like
            // the desktop window's init()). Tapping the already-open category
            // closes it.
            if (city_buttons[index].build_submenu == build_menu_submenu &&
                build_menu_open) {
                build_menu_close();
            } else {
                build_menu_open_submenu(city_buttons[index].build_submenu);
            }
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

static void draw_sunken_panel(int x, int y, int w, int h_blocks);

// City alert dialog: the same sunken text area + scrollbar geometry as the
// Message List dialog, so opening a message from the list does not move the
// text box (only its content changes). The 10 whole 16px blocks end above the
// advisor/close button row. Like the desktop dialog, the date line sits pinned
// at the top inside the box and only the body scrolls.
#define MSG_DLG_PANEL_X MSG_PANEL_X
#define MSG_DLG_PANEL_Y MSG_PANEL_Y
#define MSG_DLG_PANEL_W MSG_PANEL_W
#define MSG_DLG_PANEL_BLOCKS MSG_PANEL_BLOCKS
#define MSG_DLG_PAD 6
// Height reserved inside the box for the pinned date line.
#define MSG_DLG_DATE_ROW 20
#define MSG_DLG_FONT FONT_MEDIUM_WHITE
// The body is rich text (see copy_message_text): drawn with the rich_text
// module so inline pictures, paragraph indent and hyperlinks work like the
// desktop dialog. Same 5px line spacing the desktop picks, which over the
// font's 11px line height gives the 16px pitch scroll steps use.
#define MSG_DLG_RICH_FONT FONT_MEDIUM_WHITE
#define MSG_DLG_LINK_FONT FONT_NORMAL_RED
#define MSG_DLG_RICH_SPACING 5
// Scroll steps and drag shifts are whole lines.
#define MSG_DLG_PITCH 16

// The "go to problem" bell of disaster/invasion messages (the desktop
// dialog's image_button_go_to_problem): 27x27 in the panel just below the
// date row; when it shows, the body text starts below it instead.
#define MSG_DLG_BELL_SIZE 27
#define MSG_DLG_BELL_GAP 2
#define MSG_DLG_BELL_ROW (MSG_DLG_BELL_GAP + MSG_DLG_BELL_SIZE)
#define MSG_DLG_BELL_X (MSG_DLG_PANEL_X + MSG_DLG_PAD)
#define MSG_DLG_BELL_Y (MSG_DLG_PANEL_Y + MSG_DLG_DATE_ROW + MSG_DLG_BELL_GAP)
#define MSG_DLG_BELL_IMAGE_ID 52

// The grid offset the bell jumps to, following button_go_to_problem() in
// window/message_dialog.c: disaster messages carry it in param2, invasion
// messages derive it from param1. 0 when the current message has no problem
// location; the 26244 bound is the desktop's map-size sanity check.
static int dialog_problem_grid_offset(void)
{
    const lang_message *msg = lang_get_message(dialog_msg_text_id);
    if (!msg) {
        return 0;
    }
    if (msg->message_type != MESSAGE_TYPE_DISASTER &&
        msg->message_type != MESSAGE_TYPE_INVASION) {
        return 0;
    }
    int grid_offset = dialog_msg_param2;
    if (msg->message_type == MESSAGE_TYPE_INVASION) {
        int invasion_grid_offset = formation_grid_offset_for_invasion(dialog_msg_param1);
        if (invasion_grid_offset > 0) {
            grid_offset = invasion_grid_offset;
        }
    }
    if (grid_offset > 0 && grid_offset < 26244) {
        return grid_offset;
    }
    return 0;
}

static int message_dialog_bell_at(int x, int y)
{
    if (!dialog_problem_grid_offset()) {
        return 0;
    }
    return x >= MSG_DLG_BELL_X && x < MSG_DLG_BELL_X + MSG_DLG_BELL_SIZE &&
        y >= MSG_DLG_BELL_Y && y < MSG_DLG_BELL_Y + MSG_DLG_BELL_SIZE;
}

static int dialog_msg_lines_in_view(void)
{
    int reserved = MSG_DLG_DATE_ROW;
    if (dialog_problem_grid_offset()) {
        reserved += MSG_DLG_BELL_ROW;
    }
    return (MSG_DLG_PANEL_BLOCKS * BLOCK_SIZE - reserved - 4) /
        MSG_DLG_PITCH;
}

static int dialog_msg_scroll;
static int dialog_msg_lines;       // total body lines, from the last rich_text_draw
static int dialog_msg_pressed_arrow;
static int dialog_msg_drag_armed;
static int dialog_msg_drag_start;
static int dialog_msg_drag_scroll;
static int dialog_msg_drag_moved;
static scrollbar_type dialog_msg_scrollbar = {
    MSG_SCROLL_X, MSG_DLG_PANEL_Y,
    MSG_DLG_PANEL_BLOCKS * BLOCK_SIZE, 0, 1, 0, 0
};

// rich_text keeps its own scroll position (the rich_text_draw viewport test
// reads it), so every scroll change must go through it as well.
static void dialog_msg_set_scroll(int scroll)
{
    int max = dialog_msg_lines - dialog_msg_lines_in_view();
    if (max < 0) {
        max = 0;
    }
    if (scroll < 0) {
        scroll = 0;
    }
    if (scroll > max) {
        scroll = max;
    }
    dialog_msg_scroll = scroll;
    rich_text_reset(dialog_msg_scroll);
}

// -1 = up arrow, +1 = down arrow, 0 = not on the scrollbar's buttons.
static int dialog_msg_arrow_at(int x, int y)
{
    if (x < dialog_msg_scrollbar.x || x >= dialog_msg_scrollbar.x + 39) {
        return 0;
    }
    if (y >= dialog_msg_scrollbar.y && y < dialog_msg_scrollbar.y + 26) {
        return -1;
    }
    if (y >= dialog_msg_scrollbar.y + dialog_msg_scrollbar.height - 26 &&
        y < dialog_msg_scrollbar.y + dialog_msg_scrollbar.height) {
        return 1;
    }
    return 0;
}

static void draw_quit_dialog(void)
{
    outer_panel_draw(0, 0, N3DS_BOTTOM_WIDTH / BLOCK_SIZE, N3DS_BOTTOM_HEIGHT / BLOCK_SIZE);
    if (dialog_message_mode) {
        // City alert dialog, using the Message List's own sunken text area +
        // scrollbar geometry (see MSG_DLG_PANEL_*), so the box does not move
        // between the list and an opened message; the advisor (or help) icon
        // sits bottom-left and the close icon bottom-right.
        bottom_message_title_draw(dialog_title_text);
        draw_sunken_panel(MSG_DLG_PANEL_X, MSG_DLG_PANEL_Y, MSG_DLG_PANEL_W,
            MSG_DLG_PANEL_BLOCKS);
        // Desktop colors (smaller sizes): the date and body inside the
        // sunken box are white, like the desktop dialog's FONT_NORMAL_WHITE
        // text; only the body scrolls, the date stays pinned at the top.
        lang_text_draw_month_year_max_width(dialog_month, dialog_year,
            MSG_DLG_PANEL_X + MSG_DLG_PAD, MSG_DLG_PANEL_Y + MSG_DLG_PAD,
            MSG_DLG_PANEL_W - 2 * MSG_DLG_PAD, MSG_DLG_FONT, COLOR_WHITE);
        graphics_set_clip_rectangle(MSG_DLG_PANEL_X + 2,
            MSG_DLG_PANEL_Y + MSG_DLG_DATE_ROW,
            MSG_DLG_PANEL_W - 4,
            MSG_DLG_PANEL_BLOCKS * BLOCK_SIZE - MSG_DLG_DATE_ROW);
        // Rich text: the module handles the scroll viewport, paragraph
        // indent, inline pictures and link hit rectangles; only the visible
        // lines' links are recorded, so a tap hit test never sees stale
        // scrolled-off entries.
        rich_text_clear_links();
        dialog_msg_lines = rich_text_draw(dialog_body_text,
            MSG_DLG_PANEL_X + MSG_DLG_PAD,
            MSG_DLG_PANEL_Y + MSG_DLG_DATE_ROW + 4 +
                (dialog_problem_grid_offset() ? MSG_DLG_BELL_ROW : 0),
            MSG_DLG_PANEL_W - 2 * MSG_DLG_PAD,
            dialog_msg_lines_in_view(), 0);
        graphics_reset_clip_rectangle();

        // Scrollbar only appears when the body overflows (scrollbar_draw's
        // max_scroll_position check); it scrolls one text line per step.
        dialog_msg_scrollbar.elements_in_view = dialog_msg_lines_in_view();
        scrollbar_update_total_elements(&dialog_msg_scrollbar, dialog_msg_lines);
        dialog_msg_scrollbar.scroll_position = dialog_msg_scroll;
        scrollbar_draw(&dialog_msg_scrollbar);
        if (dialog_msg_pressed_arrow != 0) {
            // Pressed scroll arrow: overlay the +2 frame on the scrollbar
            // widget's arrow (ib id 8 = up, 12 = down), like the file dialog.
            int arrow_y = dialog_msg_pressed_arrow < 0
                ? dialog_msg_scrollbar.y
                : dialog_msg_scrollbar.y + dialog_msg_scrollbar.height - 26;
            image_draw(image_group(GROUP_OK_CANCEL_SCROLL_BUTTONS) +
                (dialog_msg_pressed_arrow < 0 ? 10 : 14),
                dialog_msg_scrollbar.x, arrow_y);
        }
        // Pressed buttons show the +2 frame, like image_button's IB_NORMAL.
        // The advisor button (28x28) sits 11px from the left and bottom
        // edges; the close icon lines up with it.
        if (dialog_problem_grid_offset()) {
            // "Go to problem" bell, as the desktop dialog's
            // image_button_go_to_problem (GROUP_SIDEBAR_BUTTONS id 52).
            image_draw(image_group(GROUP_SIDEBAR_BUTTONS) +
                MSG_DLG_BELL_IMAGE_ID + (pressed_button == 3 ? 2 : 0),
                MSG_DLG_BELL_X, MSG_DLG_BELL_Y);
            // The small blurb beside the bell, as the desktop dialog's
            // lang 12/1 line next to the same button; ellipsized so long
            // translations stop before the scrollbar.
            lang_text_draw_ellipsized(12, 1,
                MSG_DLG_BELL_X + MSG_DLG_BELL_SIZE + 8,
                MSG_DLG_BELL_Y + (MSG_DLG_BELL_SIZE - 11) / 2,
                MSG_PANEL_RIGHT - 6 -
                    (MSG_DLG_BELL_X + MSG_DLG_BELL_SIZE + 8),
                MSG_DLG_FONT);
        }
        image_draw(message_dialog_advisor_image_id(dialog_advisor) +
            (pressed_button == 1 ? 2 : 0), MSG_HELP_X, MSG_DLG_ADVISOR_Y);
        image_draw(image_group(GROUP_CONTEXT_ICONS) + 4 +
            (pressed_button == 2 ? 2 : 0), MSG_CLOSE_X, MSG_DLG_CLOSE_Y);
        return;
    }
    if (dialog_text_mode) {
        // Plain message dialog: string title, wrapped body, optional extra
        // line, and a single OK button centered at the bottom.
        bottom_title_text_draw(dialog_title_text, 30);
        text_draw_multiline(dialog_body_text, 24, 78, 272, FONT_MEDIUM_GREEN,
            COLOR_BLACK);
        if (dialog_extra_text) {
            text_draw_centered(dialog_extra_text, 32, 150, 256, FONT_MEDIUM_GREEN,
                COLOR_BLACK);
        }
        image_draw(image_group(GROUP_OK_CANCEL_SCROLL_BUTTONS) +
            (pressed_button == 1 ? 2 : 0),
            (N3DS_BOTTOM_WIDTH - 39) / 2, QUIT_BUTTON_Y);
        return;
    }
    bottom_title_draw(dialog_title_group, dialog_title_id, 30);
    lang_text_draw_centered_colored(dialog_body_group, dialog_body_id, 32, 78, 256,
        FONT_MEDIUM_GREEN, COLOR_BLACK);

    const int button_icon[] = {0, 4};
    for (int i = 0; i < 2; i++) {
        image_draw(image_group(GROUP_OK_CANCEL_SCROLL_BUTTONS) +
            button_icon[i] + (pressed_button == i + 1 ? 2 : 0),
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
// here they share one row on the backdrop's dark strip below the marble
// top-menu band (y 24-40). The 320px strip is divided into three fields —
// 100px funds, 120px date, 100px population — so the date's widest form
// ("July 1234 BC") fits without the segment-compression squeezing it.
// The Dn/Pop numbers are right-aligned to fixed column ends so the digits
// hold their position as the values change digit count.
#define CITY_VALUES_Y 26
#define FUNDS_FIELD_W 100
#define DATE_FIELD_W 120
#define FUNDS_TEXT_X 6
#define FUNDS_VALUE_END_X (FUNDS_FIELD_W - 4)
#define DATE_TEXT_X FUNDS_FIELD_W
#define DATE_BOX_W DATE_FIELD_W
#define POP_TEXT_X (FUNDS_FIELD_W + DATE_FIELD_W + 4)
#define POP_VALUE_END_X (320 - 4)

static void draw_value_right_aligned(int value, int end_x, int y, font_t font, color_t color)
{
    uint8_t num[16];
    string_from_int(num, value, 0);
    text_draw(num, end_x - text_get_width(num, font), y, font, color);
}

// Total drawn width of the date as lang_text_draw_month_year_max_width lays
// it out: month + " <year> " + AD/BC segments, each advancing one trailing
// space. Used to center the date within its field.
static int city_date_width(int month, int year)
{
    const uint8_t *month_str = lang_get_string(25, month);
    const uint8_t *bc_str = lang_get_string(20, year >= 0 ? 1 : 0);
    uint8_t num_str[24];
    int n = 0;
    num_str[n++] = ' ';
    n += string_from_int(num_str + n, year >= 0 ? year : -year, 0);
    num_str[n++] = ' ';
    num_str[n] = 0;
    int sp = font_definition_for(FONT_NORMAL_PLAIN)->space_width;
    return text_get_width(month_str, FONT_NORMAL_PLAIN) + sp
         + text_get_width(num_str, FONT_NORMAL_PLAIN) + sp
         + text_get_width(bc_str, FONT_NORMAL_PLAIN) + sp;
}

static void draw_city_values(void)
{
    int treasury = city_finance_treasury();
    color_t treasure_color = treasury < 0 ? COLOR_FONT_RED : COLOR_WHITE;
    lang_text_draw_colored(6, 0, FUNDS_TEXT_X, CITY_VALUES_Y,
        FONT_NORMAL_PLAIN, treasure_color);
    draw_value_right_aligned(treasury, FUNDS_VALUE_END_X, CITY_VALUES_Y,
        FONT_NORMAL_PLAIN, treasure_color);

    lang_text_draw_colored(6, 1, POP_TEXT_X, CITY_VALUES_Y,
        FONT_NORMAL_PLAIN, COLOR_WHITE);
    draw_value_right_aligned(city_population(), POP_VALUE_END_X, CITY_VALUES_Y,
        FONT_NORMAL_PLAIN, COLOR_WHITE);

    // Centered in the middle field. The box width only feeds the function's
    // segment-compression math: at DATE_BOX_W the widest date ("July 1234
    // BC") fits without negative padding, so the measured width above matches
    // what gets drawn.
    int month = game_time_month();
    int year = game_time_year();
    int date_x = DATE_TEXT_X + (DATE_BOX_W - city_date_width(month, year)) / 2;
    if (date_x < DATE_TEXT_X) {
        date_x = DATE_TEXT_X;
    }
    lang_text_draw_month_year_max_width(month, year,
        date_x, CITY_VALUES_Y, DATE_BOX_W, FONT_NORMAL_PLAIN, COLOR_FONT_YELLOW);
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
    // Tile the game's top-menu strip image across the backdrop's black top
    // band (y 0-23), like the desktop's refresh_background. The funds/date/
    // population row is drawn separately on the dark strip below the band.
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

// ---- Bottom-screen message list ------------------------------------------
// The messages button's list, compacting the desktop message window:
// title, Date/Subject headers, a sunken list panel, up/down scroll arrows,
// a help button, the help blurb, and a close button. Tap a row to open the
// message (the message dialog itself still renders on the top screen);
// drag scrolls. Mirrors the desktop window's data via the city/message API.

#define MSG_LIST_TOP (MSG_PANEL_Y + 2)
#define MSG_ROW_H 18
#define MSG_LIST_ROWS 8
#define MSG_DATE_X 48
#define MSG_TITLE_X 112

// The engine's own scrollbar widget (up/down arrows + percentage-placed
// dot), exactly like the desktop message window's.
static scrollbar_type message_scrollbar = {
    MSG_SCROLL_X, MSG_PANEL_Y, 10 * BLOCK_SIZE, 0, MSG_LIST_ROWS, 0, 0
};

static int message_list_max_scroll(void)
{
    int max = city_message_count() - MSG_LIST_ROWS;
    return max > 0 ? max : 0;
}

static void message_list_sync_scrollbar(void)
{
    scrollbar_update_total_elements(&message_scrollbar, city_message_count());
    message_scrollbar.scroll_position = message_list_scroll;
}

static void clamp_message_list_scroll(void)
{
    int max = message_list_max_scroll();
    if (message_list_scroll < 0) {
        message_list_scroll = 0;
    }
    if (message_list_scroll > max) {
        message_list_scroll = max;
    }
    city_message_set_scroll_position(message_list_scroll);
}

static int message_list_row_at(int x, int y)
{
    if (x < MSG_PANEL_X || x >= MSG_PANEL_RIGHT || y < MSG_LIST_TOP) {
        return -1;
    }
    int row = (y - MSG_LIST_TOP) / MSG_ROW_H;
    return row < MSG_LIST_ROWS ? row : -1;
}

// The advisor button of the message dialog. Mirrors button_advisor() in
// window/message_dialog.c: show the advisor, or fall back to the city view.
static void dialog_advisor_clicked(void)
{
    advisor_type advisor = ADVISOR_CHIEF;
    switch (dialog_advisor) {
        case MESSAGE_ADVISOR_LABOR:
            advisor = ADVISOR_LABOR;
            break;
        case MESSAGE_ADVISOR_TRADE:
            advisor = ADVISOR_TRADE;
            break;
        case MESSAGE_ADVISOR_POPULATION:
            advisor = ADVISOR_POPULATION;
            break;
        case MESSAGE_ADVISOR_IMPERIAL:
            advisor = ADVISOR_IMPERIAL;
            break;
        case MESSAGE_ADVISOR_MILITARY:
            advisor = ADVISOR_MILITARY;
            break;
        case MESSAGE_ADVISOR_HEALTH:
            advisor = ADVISOR_HEALTH;
            break;
        case MESSAGE_ADVISOR_RELIGION:
            advisor = ADVISOR_RELIGION;
            break;
        default:
            // No advisor for this message; the desktop shows a help dialog
            // here. Skip it: it reuses WINDOW_MESSAGE_DIALOG, so it would
            // need this dialog dismissed first.
            return;
    }
    // Visiting the advisor ends the message-list session. Fully dismiss the
    // dialog first (clearing the bottom-screen state and popping its window),
    // exactly like button_close, before handing over to the advisor:
    // otherwise dialog_visible keeps the stale dialog painted over the city
    // after the advisor closes, and stray taps hit its callback.
    n3ds_bottom_screen_hide_quit_dialog();
    window_go_back();
    message_list_reopen = 0;
    if (!window_advisors_show_advisor(advisor)) {
        window_city_show();
    }
}

// The "go to problem" bell of the message dialog. Mirrors
// button_go_to_problem() in window/message_dialog.c: jump the camera to the
// problem and land on the city. Like the advisor visit, this ends the
// message-list session, so the dialog is fully dismissed and the reopen flag
// cleared before the camera jump.
static void dialog_problem_clicked(void)
{
    int grid_offset = dialog_problem_grid_offset();
    n3ds_bottom_screen_hide_quit_dialog();
    window_go_back();
    message_list_reopen = 0;
    if (grid_offset > 0) {
        city_view_go_to_grid_offset(grid_offset);
    }
    window_city_show();
}

// -1 = scroll up, +1 = scroll down, 0 = not on the scrollbar's buttons.
static int message_list_arrow_at(int x, int y)
{
    if (x < message_scrollbar.x || x >= message_scrollbar.x + 39) {
        return 0;
    }
    if (y >= message_scrollbar.y && y < message_scrollbar.y + 26) {
        return -1;
    }
    if (y >= message_scrollbar.y + message_scrollbar.height - 26 &&
        y < message_scrollbar.y + message_scrollbar.height) {
        return 1;
    }
    return 0;
}

static int message_list_help_at(int x, int y)
{
    return x >= MSG_HELP_X && x < MSG_HELP_X + 27 && y >= MSG_BTN_Y - 2 &&
        y < MSG_BTN_Y + 29;
}

static int message_list_close_at(int x, int y)
{
    return x >= MSG_CLOSE_X && x < MSG_CLOSE_X + 24 && y >= MSG_BTN_Y - 2 &&
        y < MSG_BTN_Y + 26;
}

static void message_list_open_row(int row)
{
    int id = city_message_set_current(message_list_scroll + row);
    if (id < city_message_count()) {
        const city_message *msg = city_message_get(id);
        city_message_mark_read(id);
        message_list_visible = 0;
        message_list_reopen = 1;
        render_pending = 1;
        window_message_dialog_show_city_message(
            city_message_get_text_id(msg->message_type),
            msg->year, msg->month, msg->param1, msg->param2,
            city_message_get_advisor(msg->message_type), 0);
    }
}

// Sunken panel of arbitrary pixel width, assembled from tiles because panel
// widths that are not multiples of 16 would slice the bevel gradients. The
// body is drawn with inner_panel_draw, its end bevel is covered with flat
// interior tiles, and the right-edge band is placed so the highlight
// completes exactly at x + w. Band ids wrap every 35 to mirror
// inner_panel_draw's image_y cycling.
static void draw_sunken_panel(int x, int y, int w, int h_blocks)
{
    int base = image_group(GROUP_SUNKEN_TEXTBOX_BACKGROUND);
    int body_cols = (w - BLOCK_SIZE) / BLOCK_SIZE;
    inner_panel_draw(x, y, body_cols, h_blocks);
    for (int yy = 0; yy < h_blocks; yy++) {
        int id;
        if (yy == 0) {
            id = base + 1;
        } else if (yy == h_blocks - 1) {
            id = base + 43;
        } else {
            id = base + 8 + (7 * (yy - 1)) % 35;
        }
        image_draw(id, x + (body_cols - 1) * BLOCK_SIZE, y + yy * BLOCK_SIZE);
        image_draw(id, x + body_cols * BLOCK_SIZE, y + yy * BLOCK_SIZE);
    }
    for (int yy = 0; yy < h_blocks; yy++) {
        int id;
        if (yy == 0) {
            id = base + 6;
        } else if (yy == h_blocks - 1) {
            id = base + 48;
        } else {
            id = base + 13 + (7 * (yy - 1)) % 35;
        }
        image_draw(id, x + w - BLOCK_SIZE, y + yy * BLOCK_SIZE);
    }
}

static void draw_message_panel(void)
{
    draw_sunken_panel(MSG_PANEL_X, MSG_PANEL_Y, MSG_PANEL_W, 10);
}

static void draw_message_list(void)
{
    outer_panel_draw(0, 0, N3DS_BOTTOM_WIDTH / BLOCK_SIZE,
        N3DS_BOTTOM_HEIGHT / BLOCK_SIZE);
    bottom_title_draw(63, 0, 16);

    int count = city_message_count();
    if (count == 0) {
        lang_text_draw_multiline(63, 1, 24, 100, 272, FONT_NORMAL_GREEN);
        return;
    }

    // Sunken list panel, like the desktop window.
    draw_message_panel();

    graphics_set_clip_rectangle(MSG_PANEL_X, MSG_LIST_TOP,
        MSG_PANEL_RIGHT - MSG_PANEL_X, MSG_LIST_ROWS * MSG_ROW_H);
    for (int row = 0; row < MSG_LIST_ROWS; row++) {
        int index = message_list_scroll + row;
        if (index >= count) {
            break;
        }
        const city_message *msg = city_message_get(index);
        const lang_message *lang_msg =
            lang_get_message(city_message_get_text_id(msg->message_type));
        int y = MSG_LIST_TOP + row * MSG_ROW_H;
        int image_offset = lang_msg->message_type == MESSAGE_TYPE_DISASTER ? 2 : 0;
        image_draw(image_group(GROUP_ARROW_MESSAGE_PROBLEMS) +
            (msg->is_read ? 15 : 14) + image_offset, MSG_PANEL_X + 4, y + 1);
        // Tint the medium-green glyphs white/red explicitly: there are no
        // white/red variants of the medium set.
        color_t font_color = row == message_list_pressed_row ? COLOR_FONT_RED
                                                             : COLOR_WHITE;
        lang_text_draw_month_year_max_width(msg->month, msg->year, MSG_DATE_X,
            y + 3, MSG_TITLE_X - MSG_DATE_X - 4, FONT_MEDIUM_GREEN, font_color);
        text_draw(lang_msg->title.text, MSG_TITLE_X, y + 3, FONT_MEDIUM_GREEN,
            font_color);
    }
    graphics_reset_clip_rectangle();

    // Scrollbar drawn by the engine's widget (arrows + dot).
    message_list_sync_scrollbar();
    scrollbar_draw(&message_scrollbar);

    // Bottom strip: help button, blurb, close button; buttons 11px from the
    // screen edges as in the mockup. Pressed buttons show the +2 frame, like
    // image_button's IB_NORMAL.
    image_draw(image_group(GROUP_CONTEXT_ICONS) +
        (message_list_pressed_button == 1 ? 2 : 0), MSG_HELP_X, MSG_BTN_Y);
    // The blurb spans the gap between the two corner buttons with 2px clear
    // on either side (the 24x24 help icon ends at MSG_HELP_X + 24, the close
    // icon starts at MSG_CLOSE_X).
    text_draw_multiline(lang_get_string(63, 4), MSG_HELP_X + 24 + 8, MSG_BTN_Y - 4,
        MSG_CLOSE_X - 2 - (MSG_HELP_X + 24 + 8), FONT_MEDIUM_GREEN, COLOR_BLACK);
    image_draw(image_group(GROUP_CONTEXT_ICONS) + 4 +
        (message_list_pressed_button == 2 ? 2 : 0), MSG_CLOSE_X, MSG_BTN_Y);
}

// ---- Bottom-screen file dialog (load/save/delete saved games) ------------
// Modal panel following the message-list template. Name editing reuses the
// engine keyboard capture (the N3DS driver's native text input); file
// operations mirror window/file_dialog.c for the saved-game type only.

static int fd_max_scroll(void)
{
    int max = fd_list->num_files - FD_ROWS;
    return max > 0 ? max : 0;
}

static void fd_clamp_scroll(void)
{
    int max = fd_max_scroll();
    if (fd_scroll < 0) {
        fd_scroll = 0;
    }
    if (fd_scroll > max) {
        fd_scroll = max;
    }
}

static int fd_row_at(int x, int y)
{
    if (x < FD_PANEL_X || x >= FD_PANEL_X + FD_PANEL_W ||
        y < FD_LIST_Y + FD_LIST_PAD) {
        return -1;
    }
    int row = (y - FD_LIST_Y - FD_LIST_PAD) / FD_ROW_H;
    return row < FD_ROWS ? row : -1;
}

// -1 = up arrow, +1 = down arrow, 0 = not on the scrollbar's buttons.
static int fd_arrow_at(int x, int y)
{
    if (x < fd_scrollbar.x || x >= fd_scrollbar.x + 39) {
        return 0;
    }
    if (y >= fd_scrollbar.y && y < fd_scrollbar.y + 26) {
        return -1;
    }
    if (y >= fd_scrollbar.y + fd_scrollbar.height - 26 &&
        y < fd_scrollbar.y + fd_scrollbar.height) {
        return 1;
    }
    return 0;
}

// OK/Cancel buttons: the pair's right edge aligns with the list panel's
// right edge (FD_PANEL_X + FD_PANEL_W = 271), keeping the desktop's 9px gap.
#define FD_BTN_Y 198
#define FD_BTN_W 39
#define FD_BTN_CANCEL_X (FD_PANEL_X + FD_PANEL_W - FD_BTN_W)
#define FD_BTN_OK_X (FD_BTN_CANCEL_X - 9 - FD_BTN_W)

static int fd_ok_at(int x, int y)
{
    return x >= FD_BTN_OK_X && x < FD_BTN_OK_X + FD_BTN_W &&
        y >= FD_BTN_Y && y < FD_BTN_Y + 26;
}

static int fd_cancel_at(int x, int y)
{
    return x >= FD_BTN_CANCEL_X && x < FD_BTN_CANCEL_X + FD_BTN_W &&
        y >= FD_BTN_Y && y < FD_BTN_Y + 26;
}

static int fd_name_at(int x, int y)
{
    return x >= FD_PANEL_X && x < FD_PANEL_X + FD_PANEL_W &&
        y >= FD_NAME_Y && y < FD_NAME_Y + FD_NAME_H;
}

static void fd_close(void)
{
    keyboard_stop_capture();
    fd_keyboard_pending = 0;
    file_dialog_visible = 0;
    // Pop the WINDOW_FILE_DIALOG pushed when this dialog opened, so the city
    // resumes ticking. Only pops if that window is still current (a load/save
    // that already switched windows is a no-op here).
    window_file_dialog_close_bottom();
    render_pending = 1;
}

// Mirrors window/file_dialog.c's get_chosen_filename().
static const char *fd_chosen_filename(void)
{
    uint8_t selected_name[FILE_NAME_MAX];
    encoding_from_utf8(fd_selected, selected_name, FILE_NAME_MAX);
    file_remove_extension(selected_name);
    if (string_equals(selected_name, fd_typed)) {
        return fd_selected;
    }
    static char typed_file[FILE_NAME_MAX];
    encoding_to_utf8(fd_typed, typed_file, FILE_NAME_MAX,
        encoding_system_uses_decomposed());
    file_append_extension(typed_file, "sav");
    return typed_file;
}

static void fd_select_row(int row)
{
    if (row >= fd_list->num_files) {
        return;
    }
    snprintf(fd_selected, sizeof(fd_selected), "%s", fd_list->files[fd_scroll + row]);
    encoding_from_utf8(fd_selected, fd_typed, FILE_NAME_MAX);
    file_remove_extension(fd_typed);
    string_copy(fd_typed, fd_prev_seen, FILE_NAME_MAX);
    keyboard_refresh();
    fd_msg_time = 0;
}

static void fd_ok(void)
{
    const char *filename = fd_chosen_filename();
    if (fd_type != FILE_DIALOG_SAVE &&
        !file_exists(filename, NOT_LOCALIZED)) {
        fd_msg_time = time_get_millis();
        return;
    }
    if (fd_type == FILE_DIALOG_LOAD) {
        if (game_file_load_saved_game(filename)) {
            // Record the save before switching windows: leaving the city
            // calls n3ds_bottom_screen_hide_city, which closes the dialog.
            snprintf(fd_last_file, sizeof(fd_last_file), "%s", filename);
            fd_close();
            if (window_is(WINDOW_CITY)) {
                // The city window is already current; just redraw everything.
                window_invalidate();
            } else {
                // Loaded from the main menu; go straight into the city.
                window_city_show();
            }
        } else {
            fd_msg_time = time_get_millis();
        }
    } else if (fd_type == FILE_DIALOG_SAVE) {
        game_file_write_saved_game(filename);
        snprintf(fd_last_file, sizeof(fd_last_file), "%s", filename);
        fd_close();
        window_invalidate();
    } else {
        if (game_file_delete_saved_game(filename)) {
            fd_list = dir_find_files_with_extension("sav");
            if (fd_scroll + FD_ROWS >= fd_list->num_files) {
                fd_scroll--;
            }
            if (fd_scroll < 0) {
                fd_scroll = 0;
            }
        }
    }
    fd_msg_time = 0;
}

static void draw_file_dialog(void)
{
    outer_panel_draw(0, 0, N3DS_BOTTOM_WIDTH / BLOCK_SIZE,
        N3DS_BOTTOM_HEIGHT / BLOCK_SIZE);

    int title_id;
    if (fd_msg_time != 0 &&
        time_get_millis() - fd_msg_time < FD_NOT_EXIST_TIMEOUT) {
        title_id = 2;
    } else if (fd_type == FILE_DIALOG_DELETE) {
        title_id = 6;
    } else {
        title_id = fd_type;
    }
    // Same title look as the message-list template: the smaller font, which
    // leaves room between the frame and the name field (a large-font title
    // collides with it).
    lang_text_draw_centered(43, title_id, 16, 16, 288, FONT_NORMAL_BLACK);

    // Name field: two blocks tall like the desktop input_box, so the
    // sunken panel gets its full top and bottom bevel gradients.
    draw_sunken_panel(FD_PANEL_X, FD_NAME_Y, FD_PANEL_W, 2);
    text_draw_ellipsized(fd_typed, FD_PANEL_X + 6, FD_NAME_Y + 11,
        FD_PANEL_W - 12, FONT_MEDIUM_WHITE, 0);

    // File list in a sunken panel, like the message list. The panel is a whole
    // number of 16px blocks; the rows themselves use the smaller medium-green
    // font at FD_ROW_H pixels each.
    draw_sunken_panel(FD_PANEL_X, FD_LIST_Y, FD_PANEL_W, FD_PANEL_BLOCKS);
    uint8_t file[FILE_NAME_MAX];
    graphics_set_clip_rectangle(FD_PANEL_X + 2, FD_LIST_Y,
        FD_PANEL_W - 4, FD_LIST_PAD + FD_ROWS * FD_ROW_H);
    for (int row = 0; row < FD_ROWS; row++) {
        int index = fd_scroll + row;
        if (index >= fd_list->num_files) {
            break;
        }
        encoding_from_utf8(fd_list->files[index], file, FILE_NAME_MAX);
        file_remove_extension(file);
        // Scaled green font for rows (more per panel); the touched (focused)
        // row tints the same glyphs white — the white glyph set has different
        // per-letter padding, which would change the line's letter spacing.
        font_t font = FONT_MEDIUM_GREEN;
        color_t font_color = row == fd_pressed_row ? COLOR_WHITE : 0;
        text_ellipsize(file, font, FD_PANEL_W - 24);
        text_draw(file, FD_PANEL_X + 6,
            FD_LIST_Y + FD_LIST_PAD + row * FD_ROW_H, font, font_color);
    }
    graphics_reset_clip_rectangle();

    scrollbar_update_total_elements(&fd_scrollbar, fd_list->num_files);
    fd_scrollbar.scroll_position = fd_scroll;
    scrollbar_draw(&fd_scrollbar);

    // OK (check) and Cancel (X) at the bottom, pair right-aligned with the
    // list panel, plus the desktop's "Proceed?" hint to their left. Held
    // buttons show the +2 pressed frame, like image_button's IB_NORMAL.
    int ok_cancel_base = image_group(GROUP_OK_CANCEL_SCROLL_BUTTONS);
    image_draw(ok_cancel_base + (fd_pressed_button == 1 ? 2 : 0),
        FD_BTN_OK_X, FD_BTN_Y);
    image_draw(ok_cancel_base + 4 + (fd_pressed_button == 2 ? 2 : 0),
        FD_BTN_CANCEL_X, FD_BTN_Y);
    if (fd_pressed_arrow != 0) {
        // Pressed scroll arrow: overlay the +2 frame on the scrollbar widget's
        // arrow (ib id 8 = up, 12 = down).
        int arrow_y = fd_pressed_arrow < 0 ? fd_scrollbar.y
                                           : fd_scrollbar.y + fd_scrollbar.height - 26;
        image_draw(ok_cancel_base + (fd_pressed_arrow < 0 ? 10 : 14),
            fd_scrollbar.x, arrow_y);
    }
    int proceed_w = lang_text_get_width(43, 5, FONT_NORMAL_BLACK);
    lang_text_draw(43, 5, FD_BTN_OK_X - 10 - proceed_w, FD_BTN_Y + 8,
        FONT_NORMAL_BLACK);
}

// Blits a 0xRRGGBB pixel array (generated header) onto the canvas, skipping
// the engine's keyed transparency sentinel — same convention as draw_backdrop.
static void draw_pixels(int x, int y, int width, int height, const uint32_t *pixels)
{
    for (int yy = 0; yy < height; yy++) {
        uint32_t *dst = graphics_get_pixel(x, y + yy);
        const uint32_t *src = pixels + yy * width;
        for (int xx = 0; xx < width; xx++) {
            uint32_t c = *src++;
            if (c != BACKDROP_TRANSPARENT) {
                *dst++ = c;
            }
        }
    }
}

// The text API takes engine strings (const uint8_t *), not char literals.
static const uint8_t overlay_button_label[] = "Overlay";

// The bottom-screen build menu: row tiles with the item names and costs, over
// the build-menu backdrop (see draw_content, which swaps the backdrop in).
static void draw_build_menu(void)
{
    int pad = build_menu_row_pad();
    int stride = build_menu_row_stride();

    for (int i = 0; i < build_menu_num_items; i++) {
        int y = BUILD_MENU_ROW_Y + pad + stride * i;
        // Tile the row graphic across the panel like the desktop's
        // label_draw(): left cap, middle pieces, right cap. The tiles are the
        // game's own build-menu row graphics (GROUP_PANEL_BUTTON +40..48,
        // 16px wide with a 1px light seam on each side — overlapping by 1px
        // keeps the frame seamless). 182 doesn't divide evenly, so the last
        // middle piece runs under the end cap, which is drawn on top. The
        // pressed (orange) triple replaces all three while a finger holds
        // the row.
        int row_end = BUILD_MENU_ROW_X + BUILD_MENU_ROW_WIDTH;
        // The game's build-menu row tiles, indexed the way label_draw() does:
        // image_group(GROUP_PANEL_BUTTON) + 3*type + {0,1,2} (cap-left,
        // center, cap-right). The desktop build menu passes type 1 for the
        // pressed/focused row and 2 otherwise, so mirror that: type 2 is the
        // resting (brown) set, type 1 the pressed (orange-brown) set. Each
        // tile is 16px wide with a 1px light seam on each side — overlapping
        // by 1px keeps the frame seamless. 182 doesn't divide evenly, so the
        // last middle piece runs under the end cap, which is drawn on top.
        const int base = image_group(GROUP_PANEL_BUTTON) +
            40 + 3 * (i == build_menu_pressed_row ? 1 : 2);
        const int cap_left = base;
        const int center = base + 1;
        const int cap_right = base + 2;
        image_draw(cap_left, BUILD_MENU_ROW_X, y);
        for (int x = BUILD_MENU_ROW_X + BUILD_MENU_TILE_WIDTH;
             x < row_end;
             x += BUILD_MENU_TILE_WIDTH - 1) {
            if (x + BUILD_MENU_TILE_WIDTH > row_end) {
                x = row_end - BUILD_MENU_TILE_WIDTH;
            }
            image_draw(center, x, y);
            if (x + BUILD_MENU_TILE_WIDTH >= row_end) {
                break;
            }
        }
        image_draw(cap_right, row_end - BUILD_MENU_TILE_WIDTH, y);
        int type = build_menu_item_type(i);
        // Label left-aligned, cost right-aligned to the row's right edge,
        // both in the scaled green font (desktop centers the label; the
        // row is wider here).
        const int text_y = y + 5;

        // Compose the cost string first: the label must fit in the space
        // left of it. The string is composed exactly like text_draw_money's
        // ("@<digits> " + the locale's money postfix); composing it here lets
        // the same string be both measured and drawn.
        uint8_t cost_str[32];
        int cost_str_len = 0;
        int cost_type = type == BUILDING_DRAGGABLE_RESERVOIR ? BUILDING_RESERVOIR : type;
        int cost = model_get_building(cost_type)->cost;
        if (type == BUILDING_FORT) {
            cost = 0;
        }
        if (cost) {
            int len = string_from_int(cost_str, cost, 0);
            cost_str[len++] = ' ';
            const uint8_t *money_postfix = locale_translate_money_dn()
                ? lang_get_string(6, 0) : (const uint8_t *) "Dn";
            string_copy(money_postfix, cost_str + len, sizeof(cost_str) - len - 1);
            cost_str_len = len + string_length(money_postfix);
        }
        int cost_w = cost_str_len != 0 ?
            text_get_width(cost_str, FONT_MEDIUM_GREEN) : 0;

        // Mirrors desktop build_menu.c's is_all_button(): the cycling
        // "all temples" label appears only on the cycling entry inside a
        // temple submenu; on the religion page the two entries are named by
        // their language-text building names (Small/Large temple).
        const uint8_t *label;
        int label_x;
        if ((type == BUILDING_MENU_SMALL_TEMPLES &&
                build_menu_submenu == BUILD_MENU_SMALL_TEMPLES) ||
            (type == BUILDING_MENU_LARGE_TEMPLES &&
                build_menu_submenu == BUILD_MENU_LARGE_TEMPLES)) {
            label = translation_for(TR_BUILD_ALL_TEMPLES);
            label_x = BUILD_MENU_ROW_X + 5;
        } else {
            label = lang_get_string(28, type);
            label_x = BUILD_MENU_ROW_X + 6;
        }
        // Long names ("Auxiliaries - Javelin", the governor's houses,
        // "Military academy") drop to the skinnier SMALL font when they
        // cannot fit between the label's start and the cost.
        int available = row_end - 3 - cost_w - label_x;
        font_t label_font = text_get_width(label, FONT_MEDIUM_GREEN) <= available ?
            FONT_MEDIUM_GREEN : FONT_SMALL_GREEN;
        text_draw(label, label_x, text_y, label_font, 0);

        // Cost on the right, like the desktop menu item.
        if (cost_str_len != 0) {
            text_draw(cost_str, row_end - 3 - cost_w, text_y, FONT_MEDIUM_GREEN, 0);
        }
    }
}

static void draw_city_content(void)
{
    // The minimap widget draws 1:1 into this region of the (temporarily reused)
    // canvas; draw_content restores the top screen afterwards. It renders the
    // map as a diamond surrounded by black; we then mask the black corners back
    // to the marble backdrop so it sits as a diamond on the frame. Taps are
    // forwarded to widget_minimap_handle_mouse in the same coordinates.
    // The open build menu swaps in its own backdrop with the left panel given
    // to the item list, so the minimap is not drawn then.
    if (!build_menu_open) {
        graphics_set_clip_rectangle(CITY_MINIMAP_X, CITY_MINIMAP_Y,
            CITY_MINIMAP_WIDTH, CITY_MINIMAP_HEIGHT);
        // force=1: the whole bottom screen is repainted from scratch on every
        // render, so the minimap widget must always redraw its pixels instead
        // of skipping when its cache/refresh state says "no change".
        widget_minimap_draw(CITY_MINIMAP_X, CITY_MINIMAP_Y,
            CITY_MINIMAP_WIDTH, CITY_MINIMAP_HEIGHT, 1);
        graphics_reset_clip_rectangle();
        mask_minimap_corners();
    }

    draw_city_values();
    draw_menubar();

    for (int i = 0; i < CITY_BUTTON_COUNT; i++) {
        // The build menu replaces the minimap area (and the buttons around
        // it) with its list panel; those buttons stay hidden while it is open.
        if (city_button_hidden_by_build_menu(i)) {
            continue;
        }
        // The overlay button uses its own custom graphics (no engine image
        // group): pick normal vs pressed, blit the pixel array, and label it.
        if (city_buttons[i].action == CITY_ACTION_OVERLAY) {
            const uint32_t *pixels = pressed_button == i + 1 ?
                OVERLAY_BUTTON_PRESSED : OVERLAY_BUTTON_NORMAL;
            draw_pixels(city_buttons[i].x, city_buttons[i].y,
                OVERLAY_BUTTON_NORMAL_WIDTH, OVERLAY_BUTTON_NORMAL_HEIGHT, pixels);
            text_draw_centered(overlay_button_label, city_buttons[i].x, city_buttons[i].y,
                city_buttons[i].width, FONT_NORMAL_GREEN, 0);
            continue;
        }
        // Frame selection follows the desktop image_button convention:
        // +3 for disabled, +2 for the frame shown while the button is held
        // down (touch replaces the mouse-cursor hover frame, +1). Like the
        // original sidebar, the button whose menu/window is open stays
        // pressed until that menu closes.
        int image_id = image_group(city_buttons[i].group) + city_buttons[i].image_id;
        if (!city_button_enabled(i)) {
            image_id += 3;
        } else if (pressed_button == i + 1) {
            // The touch handler encodes city buttons 1-based; 0 is "none".
            image_id += 2;
        } else if (city_button_is_build_category(i) &&
                   build_menu_open &&
                   city_buttons[i].build_submenu == build_menu_parent(build_menu_submenu)) {
            // Like the original sidebar, the build category whose list is
            // open stays pressed while that list is up — including when one
            // of its submenus (farms, temples, forts) is. (The messages
            // button needs this too but the open list is drawn over it, so
            // it never shows.)
            image_id += 2;
        }
        // The source icons are 20-26px tall; clip to the slot so the border
        // stays inside the backdrop cutout.
        graphics_set_clip_rectangle(city_buttons[i].x, city_buttons[i].y,
            city_buttons[i].width, city_buttons[i].height);
        image_draw(image_id, city_buttons[i].x, city_buttons[i].y);
        graphics_reset_clip_rectangle();

        // Message count badge over the messages button, like the mockup:
        // centered in the button in the lower-right area, white with a
        // black emboss pass offset down-right (inverse of the sidebar).
        if (city_buttons[i].action == CITY_ACTION_MESSAGES) {
            int messages = city_message_count();
            if (messages > 0) {
                int bx = city_buttons[i].x + 10;
                int by = city_buttons[i].y + city_buttons[i].height - 16;
                text_draw_number_centered_colored(messages, bx + 1, by + 1, 32,
                    FONT_SMALL_PLAIN, COLOR_BLACK);
                text_draw_number_centered_colored(messages, bx, by, 32,
                    FONT_SMALL_PLAIN, COLOR_WHITE);
            }
        }
    }

    // The open dropdown draws last so it covers the backdrop's buttons.
    if (open_menu) {
        draw_dropdown(open_menu);
    }
    if (message_list_visible) {
        draw_message_list();
    }
    if (build_menu_open && !message_list_visible) {
        draw_build_menu();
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

static void draw_backdrop_build_menu(void)
{
    for (int y = 0; y < BOTTOM_BACKDROP_BUILD_MENU_HEIGHT; y++) {
        for (int x = 0; x < BOTTOM_BACKDROP_BUILD_MENU_WIDTH; x++) {
            uint32_t c = BOTTOM_BACKDROP_BUILD_MENU[y * BOTTOM_BACKDROP_BUILD_MENU_WIDTH + x];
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
    graphics_save_to_buffer(0, 0, SAVED_CANVAS_WIDTH, N3DS_BOTTOM_HEIGHT, saved_canvas);
    graphics_fill_rect(0, 0, N3DS_BOTTOM_WIDTH, N3DS_BOTTOM_HEIGHT, COLOR_BLACK);

    if (dialog_visible || city_visible) {
        // The marble backdrop is the in-game chrome; dialogs draw over it.
        // The open build menu swaps in its own backdrop variant (same chrome,
        // the left panel reserved for the item list instead of the minimap).
        if (build_menu_open && city_visible && !dialog_visible) {
            draw_backdrop_build_menu();
        } else {
            draw_backdrop();
        }
    }
    if (dialog_visible) {
        draw_quit_dialog();
    } else if (file_dialog_visible) {
        draw_file_dialog();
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
    graphics_draw_from_buffer(0, 0, SAVED_CANVAS_WIDTH, N3DS_BOTTOM_HEIGHT, saved_canvas);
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
    message_list_reopen = 0;
    focused_button = 0;
    pressed_button = 0;
    render_pending = 1;
}

int n3ds_bottom_screen_show_quit_dialog(
    int title_group, int title_id, int body_group, int body_id, n3ds_bottom_screen_dialog_callback callback)
{
    if (!create_resources()) {
        dialog_visible = 0;
        dialog_callback = NULL;
        return 0;
    }
    menu_visible = 0;
    menu_callback = NULL;
    dialog_visible = 1;
    dialog_text_mode = 0;
    dialog_message_mode = 0;
    dialog_advisor = 0;
    dialog_callback = callback;
    dialog_title_group = title_group;
    dialog_title_id = title_id;
    dialog_body_group = body_group;
    dialog_body_id = body_id;
    city_visible = 0;
    loading_visible = 0;
    focused_button = 0;
    pressed_button = 0;
    render_pending = 1;
    return 1;
}

// Generic dialog with string content and a single OK button; the main menu
// (and anything else) may stay underneath, so its state is preserved.
int n3ds_bottom_screen_show_text_dialog(const uint8_t *title, const uint8_t *body,
    const uint8_t *extra, n3ds_bottom_screen_dialog_callback callback)
{
    if (!create_resources()) {
        dialog_visible = 0;
        dialog_callback = NULL;
        return 0;
    }
    dialog_visible = 1;
    dialog_text_mode = 1;
    dialog_message_mode = 0;
    dialog_advisor = 0;
    dialog_title_text = title;
    dialog_body_text = body;
    dialog_extra_text = extra;
    dialog_callback = callback;
    focused_button = 0;
    pressed_button = 0;
    render_pending = 1;
    return 1;
}

// City message bodies are rich text ("@G<id>" inline picture, "@P" paragraph
// break, "@L" line break, "@<id>" link to another message). The rich_text
// module parses all of those, links included, so the body is kept verbatim:
// copy the raw source into a private buffer, because the language table's
// content may be replaced when a link is followed.
#define MESSAGE_TEXT_BUFFER 1024
static uint8_t message_text_buffer[MESSAGE_TEXT_BUFFER];

static void copy_message_text(const uint8_t *text)
{
    int i = 0;
    while (text && text[i] && i < MESSAGE_TEXT_BUFFER - 1) {
        message_text_buffer[i] = text[i];
        i++;
    }
    message_text_buffer[i] = 0;
}

// Bottom-screen version of the city message popup, reusing the text-dialog
// chrome: title, body and a single OK button. Returns 0 when the bottom screen
// is unavailable so the caller can fall back to the desktop dialog.
// Bottom-screen city message dialog. Follows the message-list template for
// placement: the advisor (or help) icon bottom-left and the close icon
// bottom-right on the same row as the list's buttons, with the date above the
// body like the desktop dialog. Returns 0 when the bottom screen is
// unavailable so the caller can fall back to the desktop dialog.
int n3ds_bottom_screen_show_message_dialog(int month, int year,
    const uint8_t *title, const uint8_t *body, int advisor,
    int text_id, int param1, int param2,
    n3ds_bottom_screen_dialog_callback callback)
{
    if (!create_resources()) {
        dialog_visible = 0;
        dialog_callback = NULL;
        return 0;
    }
    copy_message_text(body);
    menu_visible = 0;
    menu_callback = NULL;
    city_visible = 0;
    loading_visible = 0;
    dialog_visible = 1;
    dialog_text_mode = 1;
    dialog_message_mode = 1;
    dialog_title_text = title;
    dialog_body_text = message_text_buffer;
    dialog_extra_text = 0;
    dialog_month = month;
    dialog_year = year;
    dialog_advisor = advisor;
    dialog_msg_text_id = text_id;
    dialog_msg_param1 = param1;
    dialog_msg_param2 = param2;
    dialog_callback = callback;
    dialog_msg_scroll = 0;
    dialog_msg_lines = 0;
    dialog_msg_pressed_arrow = 0;
    // Same pairing as the desktop dialog: white body text, red links, 5px
    // spacing. reset() zeroes rich_text's scroll and forces its line
    // recalculation on the next draw.
    rich_text_set_fonts(MSG_DLG_RICH_FONT, MSG_DLG_LINK_FONT,
        MSG_DLG_RICH_SPACING);
    rich_text_reset(0);
    focused_button = 0;
    pressed_button = 0;
    render_pending = 1;
    return 1;
}

// Follow a rich-text link, like the desktop dialog's link handler: swap in
// the linked message's title and body. The date, advisor and message
// parameters stay with the original message, as on desktop. No history is
// kept: the bottom dialog has no back button, matching the desktop message
// dialog (only the manual shows one).
static void dialog_message_follow_link(int text_id)
{
    const lang_message *msg = lang_get_message(text_id);
    if (!msg || !msg->content.text) {
        return;
    }
    sound_effect_play(SOUND_EFFECT_ICON);
    dialog_title_text = msg->title.text
        ? msg->title.text : (const uint8_t *)"";
    copy_message_text(msg->content.text);
    dialog_body_text = message_text_buffer;
    // The bell follows the new message's type, like data.text_id on desktop.
    dialog_msg_text_id = text_id;
    dialog_msg_lines = 0;
    dialog_msg_set_scroll(0);
    render_pending = 1;
}

void n3ds_bottom_screen_hide_quit_dialog(void)
{
    if (dialog_visible) {
        dialog_visible = 0;
        dialog_callback = NULL;
        dialog_message_mode = 0;
        dialog_advisor = 0;
        dialog_month = 0;
        dialog_year = 0;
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

int n3ds_bottom_screen_loading_active(void)
{
    return loading_visible;
}

void n3ds_bottom_screen_show_city(void)
{
    if (!city_visible) {
        city_visible = 1;
        // The city takes over the bottom screen from the main menu (e.g.
        // after loading a save from the menu's file dialog). Clear any stale
        // menu state: the touch dispatcher prefers menu_callback over city
        // buttons, so a leftover callback would swallow or misroute the
        // first city taps.
        menu_visible = 0;
        menu_callback = NULL;
        focused_button = 0;
        pressed_button = 0;
        // A message dialog opened from the bottom-screen message list returns
        // to that list when it closes, like the desktop window stack does.
        if (message_list_reopen) {
            message_list_reopen = 0;
            message_list_visible = 1;
            message_list_pressed_row = -1;
            clamp_message_list_scroll();
        }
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
        message_list_visible = 0;
        build_menu_close();
        if (file_dialog_visible) {
            keyboard_stop_capture();
            fd_keyboard_pending = 0;
        }
        file_dialog_visible = 0;
        render_pending = texture != NULL;
    }
}

// Opens the bottom-screen message list (the HUD messages button's target).
void n3ds_bottom_screen_show_message_list(void)
{
    city_message_sort_and_compact();
    message_list_scroll = city_message_scroll_position();
    clamp_message_list_scroll();
    message_list_visible = 1;
    message_list_pressed_row = -1;
    message_list_pressed_button = 0;
    render_pending = 1;
}

// Opens the bottom-screen file dialog for saved games. Returns 0 when the
// bottom screen is unavailable so the caller can fall back to the desktop
// window. Mirrors window/file_dialog.c's init() for FILE_TYPE_SAVED_GAME.
int n3ds_bottom_screen_show_file_dialog_bottom(int dialog_type)
{
    // Entry point for opening the file dialog from the city's top-menu
    // dropdown. The menu item runs inside widget_top_menu_click, which has the
    // real WINDOW_TOP_MENU on the stack; pop it first so the dialog does not
    // open with a stale menu window underneath (mirroring the desktop handler's
    // window_go_back()). Then open the bottom-screen dialog as usual.
    if (window_is(WINDOW_TOP_MENU)) {
        window_go_back();
    }
    return n3ds_bottom_screen_show_file_dialog(dialog_type);
}

int n3ds_bottom_screen_show_file_dialog(int dialog_type)
{
    if (!create_resources()) {
        return 0;
    }
    fd_opened_from_menu = 0;
    keyboard_stop_capture();
    fd_keyboard_pending = 0;
    fd_type = dialog_type;
    fd_list = dir_find_files_with_extension("sav");
    fd_scroll = 0;
    fd_pressed_row = -1;
    fd_pressed_button = 0;
    fd_msg_time = 0;
    fd_selected[0] = 0;

    if (strlen(fd_last_file) > 0) {
        encoding_from_utf8(fd_last_file, fd_typed, FILE_NAME_MAX);
        file_remove_extension(fd_typed);
    } else if (dialog_type == FILE_DIALOG_SAVE) {
        // Suggest the default filename, like the desktop dialog.
        string_copy(lang_get_string(9, 6), fd_typed, FILE_NAME_MAX);
    } else {
        fd_typed[0] = 0;
    }
    string_copy(fd_typed, fd_prev_seen, FILE_NAME_MAX);

    // When opened from the main menu there is no city backdrop; the dialog
    // draws over the menu. Keep menu_visible set so the top screen does not
    // fall back to the desktop main-menu rendering, and remember the origin
    // so cancelling can return to the menu buttons.
    if (menu_visible && !city_visible) {
        fd_opened_from_menu = 1;
    }
    file_dialog_visible = 1;
    // Push the real WINDOW_FILE_DIALOG so the window stack knows a modal
    // dialog is open and the city pauses behind this dialog (from the main
    // menu there is no city to pause, but the stack stays consistent). The
    // window draws nothing on the top screen; this dialog renders on the
    // bottom screen. Paired with window_file_dialog_close_bottom() in fd_close.
    window_file_dialog_show_bottom();
    render_pending = 1;
    return 1;
}

int n3ds_bottom_screen_city_active(void)
{
    return city_visible;
}

int n3ds_bottom_screen_message_list_active(void)
{
    return message_list_visible;
}

int n3ds_bottom_screen_has_modal(void)
{
    // Bottom-screen overlays that are drawn over a still-visible city: the
    // load/save/delete file dialog and the top-menu dropdown. The city window's
    // background sync uses this to avoid hiding the city (and the overlay) when
    // one of these is merely the top window over a paused city — the
    // underlying-window redraw would otherwise report the city as inactive.
    return file_dialog_visible || open_menu;
}

void n3ds_bottom_screen_refresh_city(void)
{
    // The bottom screen normally only redraws on touch. City control buttons,
    // though, mirror game state that top-screen input can change without a
    // touch (e.g. right-click cancellling a build tool), so the city view
    // asks for a redraw whenever the game window has been invalidated.
    if (city_visible) {
        render_pending = 1;
    }
}

int n3ds_bottom_screen_owns_window_id(Uint32 window_id)
{
    return window && SDL_GetWindowID(window) == window_id;
}

// Handles a tap on the bottom-screen minimap. The widget drew 1:1 at
// (CITY_MINIMAP_X, CITY_MINIMAP_Y), so the tap coordinates can be forwarded
// directly to the minimap's own mouse handler — the same tile-under-finger
// jump the desktop's sidebar minimap uses.
static void handle_city_minimap_tap(int x, int y)
{
    if (x < CITY_MINIMAP_X || x >= CITY_MINIMAP_X + CITY_MINIMAP_WIDTH ||
        y < CITY_MINIMAP_Y || y >= CITY_MINIMAP_Y + CITY_MINIMAP_HEIGHT) {
        return;
    }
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
    // Dismiss the bottom-screen menu window first (resuming the city), then
    // let the desktop activation logic run: widget_top_menu_click manages its
    // own WINDOW_TOP_MENU, runs the item's handler, and pops it if the handler
    // opened no window of its own. Doing this in that order keeps the window
    // stack identical to a desktop menu click.
    widget_top_menu_close_bottom();
    if (visible_item >= 0) {
        sound_effect_play(SOUND_EFFECT_ICON);
        widget_top_menu_click(menu, visible_item);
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
    } else if ((!menu_visible && !dialog_visible && !file_dialog_visible) ||
        !event) {
        return 0;
    }

    int x = (int) (event->x * N3DS_BOTTOM_WIDTH);
    int y = (int) (event->y * N3DS_BOTTOM_HEIGHT);
    int button = 0;
    int in_bounds = x >= 0 && x < N3DS_BOTTOM_WIDTH && y >= 0 && y < N3DS_BOTTOM_HEIGHT;

    // The n3ds driver reports (0, 0) on touch-up, so remember the last
    // press/motion position: activations only fire when the finger is
    // *released* still over the button it pressed.
    if (event_type != SDL_FINGERUP) {
        touch_last_x = x;
        touch_last_y = y;
    }

    if (file_dialog_visible) {
        // Modal file dialog: drag the list to scroll, tap rows to select,
        // the name field to type, OK/Cancel to act.
        if (event_type == SDL_FINGERDOWN) {
            fd_down_x = x;
            fd_down_y = y;
            fd_drag_start = y;
            fd_drag_scroll = fd_scroll;
            fd_drag_moved = 0;
            fd_pressed_row = fd_row_at(x, y);
            int direction = fd_arrow_at(x, y);
            if (direction != 0) {
                fd_scroll += direction;
                fd_clamp_scroll();
                fd_pressed_row = -1;
                fd_pressed_arrow = direction;
                fd_msg_time = 0;
            } else if (fd_ok_at(x, y)) {
                fd_pressed_button = 1;
            } else if (fd_cancel_at(x, y)) {
                fd_pressed_button = 2;
            }
            render_pending = 1;
            return 1;
        }
        if (event_type == SDL_FINGERMOTION) {
            if ((fd_drag_start - y < 0 ? y - fd_drag_start : fd_drag_start - y) > 6) {
                fd_drag_moved = 1;
            }
            if (fd_drag_moved) {
                int shift = (2 * (fd_drag_start - y) + FD_ROW_H) / (2 * FD_ROW_H);
                fd_scroll = fd_drag_scroll + shift;
                fd_clamp_scroll();
                fd_pressed_row = -1;
                fd_pressed_button = 0;
                fd_pressed_arrow = 0;
                fd_msg_time = 0;
                render_pending = 1;
            }
            return 1;
        }
        if (event_type == SDL_FINGERUP) {
            // Global rule: a tap only fires if the finger left the screen
            // still over the same target it pressed.
            if (!fd_drag_moved) {
                int rx = touch_last_x;
                int ry = touch_last_y;
                if (fd_cancel_at(fd_down_x, fd_down_y) &&
                    fd_cancel_at(rx, ry)) {
                    sound_effect_play(SOUND_EFFECT_ICON);
                    fd_close();
                    if (!city_visible && fd_opened_from_menu) {
                        // Opened from the main menu: return to its buttons.
                        menu_visible = 1;
                    }
                } else if (fd_ok_at(fd_down_x, fd_down_y) &&
                    fd_ok_at(rx, ry)) {
                    sound_effect_play(SOUND_EFFECT_ICON);
                    fd_ok();
                } else if (fd_arrow_at(fd_down_x, fd_down_y) != 0 &&
                    fd_arrow_at(rx, ry) != 0) {
                    // Arrow taps click like the desktop scrollbar buttons.
                    sound_effect_play(SOUND_EFFECT_ICON);
                } else if (fd_name_at(fd_down_x, fd_down_y) &&
                    fd_name_at(rx, ry)) {
                    // Prepare the capture now, but launch the system keyboard
                    // from the render pass after the dialog has been redrawn
                    // (deferred pattern, like the new-career dialog's input
                    // box). Opening it here directly lost the pre-filled text.
                    keyboard_start_capture_deferred(fd_typed, FILE_NAME_MAX, 0,
                        FD_PANEL_W - 8, FONT_MEDIUM_WHITE);
                    fd_keyboard_pending = 1;
                } else {
                    int row = fd_row_at(fd_down_x, fd_down_y);
                    if (row >= 0 && fd_scroll + row < fd_list->num_files &&
                        fd_row_at(rx, ry) == row) {
                        sound_effect_play(SOUND_EFFECT_ICON);
                        fd_select_row(row);
                    }
                }
            }
            fd_pressed_row = -1;
            fd_pressed_button = 0;
            fd_pressed_arrow = 0;
            render_pending = 1;
            return 1;
        }
        return 1;
    }

    if (city_visible && message_list_visible) {
        // Modal message list: drag scrolls, tap opens a row or presses the
        // arrow/help/close buttons.
        if (event_type == SDL_FINGERDOWN) {
            message_list_down_x = x;
            message_list_down_y = y;
            message_list_drag_start = y;
            message_list_drag_scroll = message_list_scroll;
            message_list_drag_moved = 0;
            message_list_pressed_row = message_list_row_at(x, y);
            message_list_pressed_button =
                message_list_help_at(x, y) ? 1 :
                (message_list_close_at(x, y) ? 2 : 0);
            int direction = message_list_arrow_at(x, y);
            if (direction != 0) {
                message_list_scroll += direction;
                clamp_message_list_scroll();
                message_list_pressed_row = -1;
            }
            render_pending = 1;
            return 1;
        }
        if (event_type == SDL_FINGERMOTION) {
            if ((message_list_drag_start - y < 0 ? y - message_list_drag_start
                                                 : message_list_drag_start - y) > 6) {
                message_list_drag_moved = 1;
            }
            if (message_list_drag_moved) {
                // Round-to-nearest row shift from the drag origin.
                int shift = (2 * (message_list_drag_start - y) + MSG_ROW_H) /
                    (2 * MSG_ROW_H);
                message_list_scroll = message_list_drag_scroll + shift;
                clamp_message_list_scroll();
                message_list_pressed_row = -1;
                message_list_pressed_button = 0;
                render_pending = 1;
            }
            return 1;
        }
        if (event_type == SDL_FINGERUP) {
            if (!message_list_drag_moved) {
                int rx = touch_last_x;
                int ry = touch_last_y;
                if (message_list_close_at(message_list_down_x, message_list_down_y)
                    && message_list_close_at(rx, ry)) {
                    sound_effect_play(SOUND_EFFECT_ICON);
                    message_list_visible = 0;
                    message_list_reopen = 0;
                } else if (message_list_help_at(message_list_down_x,
                               message_list_down_y)
                    && message_list_help_at(rx, ry)) {
                    sound_effect_play(SOUND_EFFECT_ICON);
                    message_list_visible = 0;
                    message_list_reopen = 1;
                    render_pending = 1;
                    window_message_dialog_show(MESSAGE_DIALOG_MESSAGES,
                        window_city_draw_all);
                } else {
                    int row = message_list_row_at(message_list_down_x,
                        message_list_down_y);
                    if (row >= 0 && message_list_row_at(rx, ry) == row) {
                        sound_effect_play(SOUND_EFFECT_ICON);
                        message_list_open_row(row);
                    }
                }
            }
            message_list_pressed_row = -1;
            message_list_pressed_button = 0;
            render_pending = 1;
            return 1;
        }
        return 1;
    }

    if (city_visible && build_menu_open) {
        // Build-menu rows live on the bottom screen's left panel. Taps there
        // belong to the menu; every other tap falls through to the city
        // buttons below (no implicit close, like tapping outside on desktop
        // — the category button toggles instead).
        if (event_type == SDL_FINGERDOWN) {
            int row = build_menu_row_at(x, y);
            if (row >= 0) {
                // Press state lives in build_menu_pressed_row only; the
                // global pressed_button encodes city buttons and must stay
                // 0 so no city button draws its held frame.
                build_menu_pressed_row = row;
                render_pending = 1;
                return 1;
            }
        } else if (event_type == SDL_FINGERUP && build_menu_pressed_row >= 0) {
            // Release over the SAME row the press started on activates its
            // item (same tap rule as the city buttons); releasing anywhere
            // else cancels the press.
            int row = build_menu_row_at(touch_last_x, touch_last_y);
            if (row == build_menu_pressed_row) {
                build_menu_pressed_row = -1;
                render_pending = 1;
                sound_effect_play(SOUND_EFFECT_ICON);
                build_menu_row_clicked(row);
            } else {
                build_menu_pressed_row = -1;
                render_pending = 1;
            }
            return 1;
        }
    }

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
        if (dialog_visible && dialog_message_mode) {
            // City alert dialog scroll gestures: drag the sunken body or tap
            // the scrollbar's arrows. Taps on the advisor/close buttons and
            // plain taps fall through to the generic press/release flow below.
            if (event_type == SDL_FINGERDOWN) {
                dialog_msg_drag_start = y;
                dialog_msg_drag_scroll = dialog_msg_scroll;
                dialog_msg_drag_moved = 0;
                // Arm dragging only away from the bottom button row, so a
                // wobbly press on advisor/close does not scroll the body.
                dialog_msg_drag_armed =
                    !message_dialog_advisor_at(x, y) &&
                    !message_dialog_close_at(x, y) &&
                    !message_dialog_bell_at(x, y);
                int direction = dialog_msg_arrow_at(x, y);
                if (direction != 0) {
                    dialog_msg_set_scroll(dialog_msg_scroll + direction);
                    dialog_msg_pressed_arrow = direction;
                    render_pending = 1;
                }
            } else if (event_type == SDL_FINGERMOTION) {
                if (dialog_msg_drag_armed) {
                    int delta = dialog_msg_drag_start - y;
                    if ((delta < 0 ? -delta : delta) > 6) {
                        dialog_msg_drag_moved = 1;
                    }
                    if (dialog_msg_drag_moved) {
                        int shift =
                            (2 * delta + MSG_DLG_PITCH) /
                            (2 * MSG_DLG_PITCH);
                        dialog_msg_set_scroll(dialog_msg_drag_scroll + shift);
                        dialog_msg_pressed_arrow = 0;
                        render_pending = 1;
                    }
                }
            } else {
                // FINGERUP: a scroll gesture or arrow tap consumes the
                // release; everything else falls through so the generic flow
                // activates the advisor/close buttons.
                if (dialog_msg_drag_moved) {
                    render_pending = 1;
                    return 1;
                }
                if (dialog_msg_pressed_arrow != 0) {
                    if (dialog_msg_arrow_at(x, touch_last_y) ==
                        dialog_msg_pressed_arrow) {
                        sound_effect_play(SOUND_EFFECT_ICON);
                    }
                    dialog_msg_pressed_arrow = 0;
                    render_pending = 1;
                    return 1;
                }
                // A plain tap on a rich-text link follows it, like the
                // desktop dialog's rich_text_get_clicked_link() (which fires
                // on release). Link rects are in bottom-screen coordinates
                // recorded by the last draw, so the release-position
                // convention applies.
                {
                    mouse m;
                    memset(&m, 0, sizeof(m));
                    m.left.went_up = 1;
                    m.x = touch_last_x;
                    m.y = touch_last_y;
                    m.is_bottom_screen = 1;
                    int link = rich_text_get_clicked_link(&m);
                    if (link >= 0) {
                        dialog_message_follow_link(link);
                        render_pending = 1;
                        return 1;
                    }
                }
            }
        }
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
        // The build menu covers the minimap with its list panel, so camera
        // jumps via the diamond are not available while it is open.
        minimap_drag = city_visible && button == 0 && !build_menu_open &&
            city_minimap_at(x, y);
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
        // The N3DS SDL driver sends touch-up after resetting its coordinates
        // to (0, 0), so the release position is the last press/motion
        // position. A tap only fires if the finger left the screen over the
        // button it pressed.
        int x_release = touch_last_x;
        int y_release = touch_last_y;
        int release_button = 0;
        if (dialog_visible) {
            release_button = quit_dialog_button_at(x_release, y_release);
        } else if (city_visible) {
            int index = city_button_at(x_release, y_release);
            release_button = index >= 0 ? index + 1 : 0;
        } else {
            release_button = button_at(x_release, y_release);
        }
        int had_press = pressed_button || pressed_button == -1;
        int activate_button =
            had_press && focused_button == pressed_button &&
            release_button == pressed_button ? pressed_button : 0;
        int was_drag = minimap_drag;
        int menubar = pressed_menubar;
        int menubar_release = city_visible && !minimap_drag &&
                y_release < TOP_MENU_HEIGHT
            ? menubar_at(x_release, y_release) + 1 : 0;
        pressed_button = 0;
        focused_button = 0;
        minimap_drag = 0;
        pressed_menubar = 0;
        render_pending = 1;
        if (dialog_visible && dialog_callback && activate_button > 0) {
            // Dialogs take priority: a text dialog can be raised while the
            // main menu stays active underneath.
            sound_effect_play(SOUND_EFFECT_ICON);
            if (dialog_message_mode && activate_button == 1) {
                // Advisor button: open that advisor, as on the desktop.
                dialog_advisor_clicked();
            } else if (dialog_message_mode && activate_button == 3) {
                // "Go to problem" bell: jump to the problem, as on the desktop.
                dialog_problem_clicked();
            } else {
                // The close button, and the OK button of the other dialog
                // styles, all count as "accepted".
                dialog_callback(activate_button == 1);
            }
        } else if (menu_callback && activate_button > 0) {
            // The main menu's own handler does not play a click sound; the
            // desktop path gets one from generic/image button handling, which
            // this touch path bypasses.
            sound_effect_play(SOUND_EFFECT_ICON);
            menu_callback(activate_button, 0);
        } else if (city_visible && in_bounds) {
            if (activate_button > 0) {
                city_button_clicked(activate_button - 1);
            } else if (menubar > 0 && menubar == menubar_release) {
                // Open the dropdown on the bottom screen, below its label.
                // Push the real WINDOW_TOP_MENU (in bottom-screen mode) so the
                // city pauses while the dropdown is open, matching the desktop.
                // Like any pushed window, it closes the build menu.
                sound_effect_play(SOUND_EFFECT_ICON);
                build_menu_close();
                open_menu = menubar;
                menu_focus_item = 0;
                widget_top_menu_open_bottom(menubar);
            } else if (!build_menu_open && was_drag) {
                // Apply the last known position: a plain tap produces no
                // motion events, and the driver resets coordinates on
                // touch-up. Re-applying an already-applied drag position is
                // a harmless no-op.
                handle_city_minimap_tap(minimap_last_x, minimap_last_y);
            } else if (!build_menu_open && city_minimap_at(x_release, y_release)) {
                handle_city_minimap_tap(x_release, y_release);
            }
        }
    }
    return 1;
}

void n3ds_bottom_screen_render(void)
{
    // Keep the minimap's viewport rectangle in sync while the city camera
    // scrolls: the game-side scroll sources never touch the bottom screen's
    // event machinery, so poll the camera here instead.
    if (city_visible) {
        int camera_x, camera_y;
        city_view_get_camera(&camera_x, &camera_y);
        if (camera_x != minimap_camera_x || camera_y != minimap_camera_y) {
            minimap_camera_x = camera_x;
            minimap_camera_y = camera_y;
            render_pending = 1;
        }
    }
    if (file_dialog_visible) {
        // Launch a keyboard armed by a name-field tap only once the dialog
        // below has actually been redrawn; draw_content() clears
        // render_pending, so reaching the present step means the fresh frame
        // is on screen. Resuming re-sets the initial-text hint, so the system
        // keyboard opens pre-filled with the current name.
        if (fd_keyboard_pending && !render_pending) {
            fd_keyboard_pending = 0;
            keyboard_resume_capture();
        }
        // Typed text (through the system keyboard) and the 500ms not-exist
        // message expire without any touch events, so keep the dialog
        // redrawing while either is active.
        if (fd_msg_time != 0) {
            if (time_get_millis() - fd_msg_time >= FD_NOT_EXIST_TIMEOUT) {
                fd_msg_time = 0;
            }
            render_pending = 1;
        }
        if (keyboard_is_capturing()) {
            render_pending = 1;
        }
    }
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
