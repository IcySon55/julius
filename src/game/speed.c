#include "game/speed.h"

#include "building/construction.h"
#include "core/time.h"
#include "game/settings.h"
#include "game/state.h"
#include "graphics/window.h"
#include "input/scroll.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#endif

/*
 * Weak default: an overloaded platform still advances the city on any frame that
 * overran a tick, but never by more than MAX_TICKS_PER_FRAME. Platforms with
 * spare headroom override this to run more per frame. Weak linkage is a
 * GCC/Clang extension; MSVC gets a plain default (no MSVC platform overrides
 * it today, and a strong definition still links).
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak))
#endif
int platform_get_max_ticks_per_frame(void)
{
    return MAX_TICKS_PER_FRAME;
}

static const time_millis MILLIS_PER_TICK_PER_SPEED[] = {
    702, 502, 352, 242, 162, 112, 82, 57, 37, 22, 16
};
static const time_millis MILLIS_PER_HYPER_SPEED[] = {
    702, 16, 8, 5, 3, 2
};

static struct {
    int last_check_was_valid;
    time_millis last_update;
} data;

int game_speed_get_elapsed_ticks(void)
{
    int last_check_was_valid = data.last_check_was_valid;
    data.last_check_was_valid = 0;
    if (game_state_is_paused()) {
        return 0;
    }
#ifdef __3DS__
    // Desktop pauses here implicitly: the message list is its own window and
    // falls into the switch's default (no ticking). On the 3DS the list is a
    // bottom-screen overlay drawn over a still-current WINDOW_CITY, so the
    // same "stop ticking while it is open" has to be explicit.
    if (n3ds_bottom_screen_message_list_active()) {
        return 0;
    }
#endif
    int millis_per_tick = 1;
    switch (window_get_id()) {
        default:
            return 0;
        case WINDOW_CITY:
        case WINDOW_CITY_MILITARY:
        case WINDOW_SLIDING_SIDEBAR:
        case WINDOW_OVERLAY_MENU:
        case WINDOW_MILITARY_MENU:
        case WINDOW_BUILD_MENU: {
            int speed = setting_game_speed();
            if (speed < 10) {
                return 0;
            } else if (speed <= 100) {
                millis_per_tick = MILLIS_PER_TICK_PER_SPEED[speed / 10];
            } else {
                if (speed > 500) {
                    speed = 500;
                }
                millis_per_tick = MILLIS_PER_HYPER_SPEED[speed / 100];
            }
            break;
        }
        case WINDOW_EDITOR_MAP:
            millis_per_tick = MILLIS_PER_TICK_PER_SPEED[7]; // 70%, nice speed for flag animations
            break;
    }
    if (building_construction_in_progress()) {
        return 0;
    }
    if (scroll_in_progress() && !scroll_is_smooth()) {
        return 0;
    }

    time_millis now = time_get_millis();
    time_millis diff = now - data.last_update;
    data.last_check_was_valid = 1;
    if (!last_check_was_valid) {
        // returning to map from another window or pause: always force a tick
        data.last_update = now;
        return 1;
    }
    int max_ticks = platform_get_max_ticks_per_frame();
    int ticks = diff / millis_per_tick;
    if (!ticks) {
        return 0;
    } else if (ticks <= max_ticks) {
        data.last_update = now - (diff % millis_per_tick); // account for left-over millis in this frame
        return ticks;
    } else {
        data.last_update = now;
        return max_ticks;
    }
}
