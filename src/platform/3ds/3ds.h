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
 * bottom touchscreen (index 1). The main-menu controls are rendered on the
 * bottom screen; elsewhere it remains available for touchpad input.
 *
 * The top panel is physically 800x240. Stereoscopic 3D splits it into two
 * 400x240 images; libctru's wide mode instead uses all 800 columns for a single
 * image, with scanlines half as tall as usual. So wide mode really does add
 * horizontal resolution: the game is shown at 1:1 horizontally instead of being
 * halved.
 *
 * Wide mode is enabled through the SDL_N3DS_WIDE_SCREEN hint (see
 * ext/sdl2-3ds) and is unavailable on the Old 2DS, where the driver falls back
 * to 400x240. Both modes end up with the same N3DS_LOGICAL_* canvas, so the
 * window width must not be used for layout decisions.
 */
#define N3DS_TOP_WIDTH_WIDE 800
#define N3DS_TOP_WIDTH_NARROW 400
#define N3DS_TOP_HEIGHT 240
#define N3DS_BOTTOM_WIDTH 320
#define N3DS_BOTTOM_HEIGHT 240

/*
 * Logical canvas Julius renders into. In wide mode an 800x240 window maps to
 * this with a horizontal scale of 1 and a vertical scale of 0.5, which matches
 * the half-height scanlines: the result looks exactly like the old 400x240
 * narrow mode, only sharper horizontally. On the Old 2DS the same canvas is
 * scaled uniformly by 0.5.
 */
#define N3DS_LOGICAL_WIDTH 800
#define N3DS_LOGICAL_HEIGHT 480

#define PLATFORM_ENABLE_INIT_CALLBACK
void platform_init_callback(void);

/*
 * Returns non-zero when running on New 3DS family hardware (New 3DS, New 3DS XL,
 * New 2DS XL), which has a faster CPU and more memory than the original models.
 * Detected at runtime from apt:srvrd, so a single build works on every model;
 * returns 0 on the Old 3DS/Old 2DS and when detection fails.
 */
int platform_is_new_3ds(void);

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
