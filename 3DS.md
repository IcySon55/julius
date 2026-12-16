# Julius on Nintendo 3DS

## Current status

The 3DS port is working on real hardware. The most recent hardware feedback confirms that the circle-pad dead-zone eliminates cursor drift. Cursor motion is improved by vblank pacing but is still reported as less smooth than desired; the actual frame rate has not yet been measured. Normal application exit has succeeded on hardware after fixing a DSP-sleep teardown hang, though an earlier test reported two interruptions to the system background music during exit.

The port is maintained on the `3ds` branch. Its implementation follows the project's existing SDL2 platform structure and adds 3DS-specific behavior under `__3DS__` / `NINTENDO_3DS`.

## Hardware, display, and game data

- Game data is loaded from `sdmc:/3ds/julius/` (`N3DS_PATH_PREFIX` in [src/platform/3ds/3ds.h](src/platform/3ds/3ds.h)). Put the Caesar III data files there.
- The 3DS audio backend needs DSP access. Provide `sdmc:/3ds/dspfirm.cdc` or launch through a homebrew environment that supplies the `hb:ndsp` handle. Without either, the game logs that audio is unavailable.
- The top panel's wide mode is real **800x240** output, not a 400-pixel image stretched across the panel. SDL wide mode is requested before `SDL_Init` through `SDL_N3DS_WIDE_SCREEN` in [src/platform/julius.c](src/platform/julius.c) and implemented in [ext/sdl2-3ds/0001-n3ds-800x240-wide-top-screen.patch](ext/sdl2-3ds/0001-n3ds-800x240-wide-top-screen.patch).
- Julius retains an 800x480 logical canvas. In wide mode it maps to physical 800x240 with scale `(1.0, 0.5)`: all 800 horizontal columns carry image detail, while the console's wide scanlines halve the vertical dimension. This preserves the 4:3 logical image without horizontal resampling. The original 2DS does not support wide mode and falls back to 400x240 with `(0.5, 0.5)` scaling. New 2DS XL and New 3DS models support wide mode.
- The SDL n3ds driver uses a software framebuffer. This is why the port can use the wide framebuffer without a separate GPU texture path.

## Controls

Default 3DS bindings are defined in [src/platform/joystick.c](src/platform/joystick.c):

| Control | Action |
| --- | --- |
| Circle pad | Move mouse cursor |
| D-pad | Move mouse cursor |
| L / R | Faster / slower cursor |
| A / B | Left / right mouse button |
| C-stick | Scroll window or map |
| ZL / ZR | Rotate map |
| X / Y | Increase / decrease game speed |
| START | Show virtual keyboard |
| SELECT | Cycle touch type |
| Bottom touchscreen | Touchpad input (default mode) |

## Input dead-zone and frame pacing

The 3DS raw circle-pad values are only about +/-160. SDL's n3ds joystick driver scales them to the SDL axis range by about 204.8x per raw unit. Julius already had a hardcoded SDL-axis dead-zone, but on 3DS the amplification made resting jitter and tiny stick deflections large enough to creep the cursor. Any non-zero cursor-axis input could also prevent physical mouse/touch button state from being sampled.

[ext/sdl2-3ds/0002-n3ds-stick-deadzone-and-vsync.patch](ext/sdl2-3ds/0002-n3ds-stick-deadzone-and-vsync.patch) applies a **radial dead-zone of 20 raw units before SDL scales the readings**. It is applied to both the circle pad and C-stick. This is a fixed default, not a Julius user setting, so all 3DS players get the same behavior. The SDL hint `SDL_N3DS_AXIS_DEADZONE` remains an internal tuning escape hatch (clamped to 0..160), not a game configuration option.

The same patch makes the framebuffer driver wait for `gspWaitForVBlank()` before copying into the back buffer and swapping. Previously the 3DS SDL software renderer advertised `SDL_RENDERER_PRESENTVSYNC`, but its framebuffer driver never waited for vblank, leaving the game loop unpaced. The optional `SDL_N3DS_VSYNC` hint can disable the wait for diagnosis.

Cursor movement is computed once per rendered frame. With vblank pacing, the display can show at most one cursor update per refresh (nominally 60 Hz). More input polling could reduce latency, but cannot create extra visible frames. If further smoothness work is needed, measure actual frame pacing first; if it is already stable, tune cursor response or decouple input sampling from rendering rather than blindly increasing the render rate. The project's `DRAW_FPS` instrumentation is selective (city and a few related windows), so it may not report every screen.

## Memory and shutdown

The 3DS title requests 64 MiB normal system mode and 124 MiB extended mode in the CIA packaging settings. libctru's default heap setup could request one contiguous allocation larger than the normal heap's addressable window and break before `main()`. [src/platform/3ds/3ds.c](src/platform/3ds/3ds.c) supplies `__system_allocateHeaps()` to respect the 96 MiB normal-heap virtual window (leaving 4 MiB slack), use the remaining granted memory for the linear heap, and retry with smaller normal-heap allocations if needed. The decoded game graphics need roughly 50 MiB of normal heap; the SDL software path needs comparatively little linear memory.

The earlier close-from-HOME hang was traced to the DSP being left asleep when the app exits while suspended. SDL's `ndspExit()` joins an audio thread that can remain blocked waiting for a DSP wakeup. `platform_prepare_exit()` calls libctru's `aptDspCancel()` before teardown to release the sleeping thread and avoid the hang.

Optional shutdown tracing is enabled by configuring with `-DN3DS_EXIT_TRACE=ON`. It records the exit path, HOME/DSP hooks, and blocking primitives to `sdmc:/3ds/julius/exit-trace.txt`; a watchdog reports prolonged shutdown. The current trace build is `build-trace`. Keep this disabled for ordinary releases; detailed tracing is diagnostic and can affect timing.

## Build and packaging

### Prerequisites and dependency setup

The 3DS toolchain is devkitPro/devkitARM. The normal build flow uses the Docker container `n3dsdev` based on `devkitpro/devkitarm:20260610`, with the repository mounted at `/build/git`.

The CI helper scripts describe the setup:

1. `.ci_scripts/setup_environment.sh` creates `n3dsdev` and builds/copies `makerom` and `bannertool` into it when needed.
2. `.ci_scripts/install_dependencies.sh` builds SDL2 and SDL2_mixer for 3DS. `install_sdl_3ds()` applies the patches in `ext/sdl2-3ds/` to SDL2 2.32.8 before installing it into the container's 3DS portlibs.
3. `.ci_scripts/run_cmake.sh` configures the n3ds target; `.ci_scripts/run_build.sh` builds it.

If configuring a fresh build directory manually, run inside the container:

```sh
git config --global --add safe.directory /build/git
/opt/devkitpro/portlibs/3ds/bin/arm-none-eabi-cmake \
  -DCMAKE_BUILD_TYPE=Release -DTARGET_PLATFORM=n3ds \
  -B build-ship -S .
cd build-ship
make julius_3dsx julius_cia -j8
```

A CIA is produced only when both `makerom` and `bannertool` are available at CMake configure time. If either is missing, CMake still builds the 3DSX and skips CIA packaging. `build-ship` is the release configuration; `build-trace` is configured with `N3DS_EXIT_TRACE=ON` for shutdown diagnostics.

### Package outputs

The `julius_3dsx` target produces a Homebrew Launcher executable; `julius_cia` produces an installable CIA. The CIA title ID verified in the generated TMD is `000400000DD1E000`. CIA packaging is optional at configure time and requires both `makerom` and `bannertool`.

The `3ds/` directory is local scratch/output (gitignored), and may contain hardware logs, crash dumps, debugger files, and staged binaries. Do not clean it recursively.

## Debugging and known caveats

- Normal logs are available as `julius-log.txt` in the game data folder. The 3DS startup log includes detected screen dimensions, resource memory, SDL driver, and whether DSP firmware was found.
- Use the CIA for installed-title hardware testing and the 3DSX for Homebrew Launcher testing. The trace 3DSX is only for shutdown investigations.
- A prior Rosalina debugging attempt attached to a suspended background process and froze the console. For live debugging, use Rosalina's “Force-debug next application at launch” with a fresh launch; do not attach to an already-suspended background instance.
- Azahar 2127.1.1 did not correctly composite the 800-pixel wide framebuffer; this was addressed upstream in azahar-emu/azahar#2976. Azahar 2128.0-alpha1 was used for subsequent emulator checks. Azahar pauses rendering when unfocused and does not accept the synthetic input used in earlier tests, so foreground it before evaluating frame pacing or controls.
- The remaining user-reported issue is cursor smoothness. The dead-zone fix is confirmed working on hardware; no current frame-rate measurement has established whether the remaining roughness comes from dropped frames, input sampling, or cursor acceleration.
