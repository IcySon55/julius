#ifndef PLATFORM_3DS_H
#define PLATFORM_3DS_H

#ifdef __3DS__

#include <stdint.h>

/*
 * libctru's __appInit mounts the SD card as "sdmc:/" (not "sd:/") before main
 * runs, so game files live under sdmc:/3ds/julius/.
 */
#define N3DS_PATH_PREFIX "sdmc:/3ds/julius/"

/*
 * The SDL2 n3ds driver exposes two displays: the top screen (index 0) and the
 * bottom touchscreen (index 1). Julius renders to the top screen and uses the
 * bottom screen as a touchpad.
 *
 * The top screen is 400x240, or 800x240 when libctru's wide mode is enabled via
 * the SDL_N3DS_WIDE_SCREEN hint (see ext/sdl2-3ds). Wide mode is unavailable on
 * the Old 2DS, where the driver falls back to 400x240, so these constants are
 * only the maximum and must not be used for layout decisions.
 */
#define N3DS_TOP_WIDTH_WIDE 800
#define N3DS_TOP_WIDTH_NARROW 400
#define N3DS_TOP_HEIGHT 240
#define N3DS_BOTTOM_WIDTH 320
#define N3DS_BOTTOM_HEIGHT 240

#define PLATFORM_ENABLE_INIT_CALLBACK
void platform_init_callback(void);

#define PLATFORM_USE_SOFTWARE_CURSOR

/*
 * Called once just before the teardown, while everything is still alive. Used
 * to undo state that would otherwise make the service shutdown block forever,
 * e.g. a DSP that is still asleep because the app is being closed from the
 * HOME menu.
 */
void platform_prepare_exit(void);

/*
 * Hook libctru runs first during process exit, while the SD card is still
 * mounted. libctru's headers do not declare it, so we declare it here.
 */
void userAppExit(void);

#endif // __3DS__
#endif // PLATFORM_3DS_H
