#include "animation.h"

#include "core/time.h"
#ifdef __3DS__
#include "platform/3ds/bottom_screen.h"
#endif

#define MAX_ANIM_TIMERS 51

static struct {
    time_millis last_update;
    int should_update;
} timers[MAX_ANIM_TIMERS];

void game_animation_init(void)
{
    for (int i = 0; i < MAX_ANIM_TIMERS; i++) {
        timers[i].last_update = 0;
        timers[i].should_update = 0;
    }
}

void game_animation_update(void)
{
    time_millis now_millis = time_get_millis();
    for (int i = 0; i < MAX_ANIM_TIMERS; i++) {
        timers[i].should_update = 0;
    }
#ifdef __3DS__
    // Desktop hides the city while the message list window is open, so its
    // animations never show; the 3DS list is a bottom-screen overlay over a
    // still-drawn top-screen city/minimap, so freeze the timers here to match
    // the tick stoppage in game_speed_get_elapsed_ticks(). last_update is
    // left untouched, so animations resume cleanly when the list closes.
    if (n3ds_bottom_screen_message_list_active()) {
        return;
    }
#endif
    unsigned int delay_millis = 0;
    for (int i = 0; i < MAX_ANIM_TIMERS; i++) {
        if (now_millis - timers[i].last_update >= delay_millis) {
            timers[i].should_update = 1;
            timers[i].last_update = now_millis;
        }
        delay_millis += 20;
    }
}

int game_animation_should_advance(int speed)
{
    return timers[speed].should_update;
}
