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
- The `N3DS_NO_WIDE_SCREEN` compile definition (in [src/platform/julius.c](src/platform/julius.c)) disables the wide-mode hint entirely, for emulator testing where the console model cannot be forced to Old 2DS (the SDL fallback trigger). It is applied only to the `julius_emu` target; hardware builds (CIA and the regular 3DSX) must never define it.
- Startup presents the title-card artwork and a "Loading..." progress bar on the bottom screen before initializing audio and loading the intro music, so any delay there is visible rather than a blank screen. The bar spans main/empire graphics, enemy graphics, fonts, and model loading. Sound-effect paths are resolved only when first used instead of probing every sound file during startup. Graphics files are read and converted in chunks with short yields so audio can keep filling its buffer. Startup then opens the main menu directly without a title-card input prompt.
- The Quit Empire confirmation uses the full bottom screen on 3DS, with touchscreen Yes/No targets; other popup dialogs retain their normal behavior.
- In the city view, the top screen is a clear, full-width map view (no sidebar or top menu), and the bottom screen replaces the sidebar with a minimap and control panel. Tapping the minimap jumps the camera, exactly like the desktop sidebar minimap. The control buttons cover messages, go-to-problem, map rotation (north/left/right), the four primary build menus (houses, land, roads, water), undo, overlays, pause, and cancel-construction. Undo and cancel only appear when they are actionable. The top screen keeps the stylus for map interaction while the bottom screen handles touch, so both work at the same time.
- The city bottom screen is being reworked to match a handheld-style HUD mockup (`3ds/samples/bottom_screen_example.png`). A marble dialog-panel backdrop (`res/3ds/bottom_screen_backdrop.png`, 320x240) is the base layer (also under the quit dialog), with transparent cutouts for the live widgets. It is converted to the engine's native `0xRRGGBB` pixel format (keyed transparency `0xf700ff`) by `extracted-graphics/png_to_engine.py` into a generated C array, and blitted into the canvas before the widgets. The minimap is clamped to a diamond slot: it renders into its bounding rectangle and the four corners outside the diamond are masked back to the backdrop marble. The control buttons are laid out per the mockup: left column has review-assignment and point-north; the overlays menu reuses the old collapse-sidebar slot; a 3x4 grid opens the twelve building categories (housing, land, roads / water, health, temples / education, entertainment, government / engineering, security, industry); the bottom row is cancel-undo, messages, and cycle-trouble-spots; rotate left/right sit below the minimap. Cancel-undo cancels an active construction or undoes the last step. Buttons follow the desktop sidebar's enable rules: build categories with no available buildings, messages with none, go-to-problem with no problem area, and cancel-undo with nothing to cancel or undo all draw the dimmed frame (image_id + 3) and ignore taps. Remaining phase: the top menu bar (File/Options/Help/Advisors), advisor portrait, and date/speed/population readouts over the baked-in rounded panels.
- At the main menu, the top screen shows the backdrop and version number while the bottom touchscreen shows the six menu controls. Touch activates the same actions as the existing menu buttons; outside the main menu, the bottom screen remains the game's touchpad. Bottom-window size events are isolated from top-screen scaling, and the bottom window does not steal keyboard focus from the top. The new-career name field waits for a touch before opening the native keyboard, so the entry screen renders first. The keyboard starts with the current input-box text and replaces it when confirmed.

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
| Bottom touchscreen | Main-menu buttons; touchpad input outside the main menu |

## Input dead-zone and frame pacing

The 3DS raw circle-pad values are only about +/-160. SDL's n3ds joystick driver scales them to the SDL axis range by about 204.8x per raw unit. Julius already had a hardcoded SDL-axis dead-zone, but on 3DS the amplification made resting jitter and tiny stick deflections large enough to creep the cursor. Any non-zero cursor-axis input could also prevent physical mouse/touch button state from being sampled.

[ext/sdl2-3ds/0002-n3ds-stick-deadzone-and-vsync.patch](ext/sdl2-3ds/0002-n3ds-stick-deadzone-and-vsync.patch) applies a **radial dead-zone of 20 raw units before SDL scales the readings**. It is applied to both the circle pad and C-stick. This is a fixed default, not a Julius user setting, so all 3DS players get the same behavior. The SDL hint `SDL_N3DS_AXIS_DEADZONE` remains an internal tuning escape hatch (clamped to 0..160), not a game configuration option.

The same patch makes the top-screen framebuffer driver wait for `gspWaitForVBlank()` before copying into the back buffer and swapping. The bottom-screen menu render follows the top-screen present without an additional vblank wait, so a second window does not halve the frame rate. Previously the 3DS SDL software renderer advertised `SDL_RENDERER_PRESENTVSYNC`, but its framebuffer driver never waited for vblank, leaving the game loop unpaced. The optional `SDL_N3DS_VSYNC` hint can disable the wait for diagnosis.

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

A CIA is produced only when both `makerom` and `bannertool` are available at CMake configure time. If either is missing, CMake still builds the 3DSX and skips CIA packaging. `build-ship` is the release configuration; `build-trace` is configured with `N3DS_EXIT_TRACE=ON` for shutdown diagnostics. In `build-ship`, `make julius_3dsx` produces both `julius.3dsx` (wide mode, hardware) and `julius-emu.3dsx` (narrow mode, emulator testing); the `julius_emux` target builds only the emulator variant. `.ci_scripts/build_3ds_release.ps1` builds the CIA and the emulator 3DSX from `build-ship`.

### Package outputs

The `julius_3dsx` target produces a Homebrew Launcher executable; `julius_cia` produces an installable CIA. The CIA title ID verified in the generated TMD is `000400000DD1E000`. CIA packaging is optional at configure time and requires both `makerom` and `bannertool`. Every 3DSX build also copies itself to `julius-emu.3dsx` in the same directory, so the emulator-named artifact stays up to date with normal builds.

The `3ds/` directory is local scratch/output (gitignored), and may contain hardware logs, crash dumps, debugger files, and staged binaries. Do not clean it recursively.

## Debugging and known caveats

- Normal logs are available as `julius-log.txt` in the game data folder. The 3DS startup log includes detected screen dimensions, resource memory, SDL driver, and whether DSP firmware was found.
- Use the CIA for installed-title hardware testing and the 3DSX for Homebrew Launcher testing. The trace 3DSX is only for shutdown investigations.
- A prior Rosalina debugging attempt attached to a suspended background process and froze the console. For live debugging, use Rosalina's “Force-debug next application at launch” with a fresh launch; do not attach to an already-suspended background instance.
- Azahar 2127.1.1 did not correctly composite the 800-pixel wide framebuffer; this was addressed upstream in azahar-emu/azahar#2976. Azahar 2128.0-alpha1 was used for subsequent emulator checks. Azahar pauses rendering when unfocused and does not accept the synthetic input used in earlier tests, so foreground it before evaluating frame pacing or controls.
- The remaining user-reported issue is cursor smoothness. The dead-zone fix is confirmed working on hardware; no current frame-rate measurement has established whether the remaining roughness comes from dropped frames, input sampling, or cursor acceleration.
