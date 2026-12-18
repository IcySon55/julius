#ifndef GAME_SPEED_H
#define GAME_SPEED_H

/**
 * @file
 * Base upper bound for simulation ticks run per frame. Platforms with spare CPU
 * headroom may raise it by overriding platform_get_max_ticks_per_frame();
 * see platform/3ds/3ds.c on the 3DS port.
 */
#define MAX_TICKS_PER_FRAME 20

int game_speed_get_elapsed_ticks(void);

/**
 * @return How many simulation ticks a single frame may run.
 *
 * Bounds the work one frame does when the machine falls behind, so an overloaded
 * machine still advances the city without digging a deeper backlog. Declared weak
 * in game/speed.c and returns MAX_TICKS_PER_FRAME unless a platform overrides it.
 */
int platform_get_max_ticks_per_frame(void);

#endif // GAME_SPEED_H
