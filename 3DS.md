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
- Startup presents the title-card artwork and a "Loading..." progress bar on the bottom screen before initializing audio and loading the intro music, so any delay there is visible rather than a blank screen. The bar spans main/empire graphics (0–70), enemy graphics (70–77), fonts (77–90), the dialog-graphics bitmap cache (90–98), and a one-time scan of the base directory into the file cache (98–100). The ranges are the `PROGRESS_*` defines in [src/game/game.c](src/game/game.c); every phase must map its 0–100 into its own band so the bar advances smoothly and never jumps backwards. The dialog-cache band is weighted by **external image bytes**, not group index or image count: `image_cache_group` tallies the `data_length` of the group's external images and its callback reports running bytes, while `cache_dialog_graphics` sums the grand total across all groups and maps cumulative decoded bytes onto the band. This keeps the bar moving in proportion to the real decode work rather than freezing on heavy groups and jumping at cheap ones. Sound-effect paths are resolved only when first used instead of probing every sound file during startup. Graphics files are read and converted in chunks with short yields so audio can keep filling its buffer. Startup then opens the main menu directly without a title-card input prompt.
- Lazy I/O warmups: the `USE_FILE_CACHE` directory cache is scanned eagerly at startup (`platform_file_manager_cache_warm_base_dir()` in `game_init`), so the first file dialog no longer pays a multi-second SD-card scan, and sound path resolution finds the base listings warm. Two things made an earlier warmup ineffective and were fixed: (1) the 3DS SDL driver reports `SDL_WINDOWEVENT_SHOWN` once at startup — *after* `game_init` — and the shared window handler had been calling `platform_file_manager_cache_invalidate()` on every SHOWN, throwing the warm scan away, so that invalidate is now skipped on `__3DS__`; (2) the cache is keyed by the raw directory string, so a warmup of `""` was not found by a later listing of `"."` — `dir_key()` now canonicalizes `"."` and `""` to one entry. When the city is first shown, `warmup_message_resources()` in `window/city.c` re-caches the message-popup image groups and pre-loads `SOUND_EFFECT_ICON`/`FANFARE`/`FANFARE_URGENT` via `sound_device_warm_channels()`, so the first city message popup does not freeze the game decoding bitmaps and loading WAVs from the SD card.
- External-bitmap cache: the engine stores many small UI graphics (dialog buttons, icons, panels, message popups) as *external* bitmaps that `load_external_data()` in [src/core/image.c](src/core/image.c) would re-read and re-decode from the SD card on **every** draw. `image_init()` now allocates a dedicated cache arena (`EXTERNAL_CACHE_DATA_SIZE`, ~4 MiB) plus a per-id pointer table; the first `image_data()` of an external image decodes it into the arena and memoizes the pointer, so later draws are a memory read. `image_load_climate()` clears the cache when the index is (re)loaded, since external offsets are renumbered; if the arena is full or allocation failed (low-memory platforms) the cache is simply disabled and images fall back to the old decode-on-draw behavior. `image_cache_group(group, count)` pre-decodes a whole group, and `cache_dialog_graphics()` in `game_init` calls it during startup for the dialog and message-popup groups so the first file dialog and first message popup draw from memory with no I/O stall.
- The Quit Empire confirmation uses the full bottom screen on 3DS, with touchscreen Yes/No targets; other popup dialogs retain their normal behavior.
- City message popups (debt/bailout, fires, riots, population milestones, Caesar's requests) render on the bottom screen with the message list's button styling. Message video still plays on the top screen; see "Porting the city message popup" below for the open items.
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

### C-stick map-scroll diagnostics

The report "the second analog stick stopped scrolling the map" could not be
reproduced from the code: the whole chain (SDL n3ds driver axes 2/3 →
`N3DS_RIGHT_ANALOG_*` → `MAPPING_ACTION_SCROLL_MAP_*` → `translate_map_scrolling`
→ `scroll_arrow_*` → `scroll_get_delta`) is shared with the other console
ports and audited intact, and the startup log already records which path
registered the controller (`Game controller found. Setting default gamepad
mapping.` vs. the raw `default_mapping` in `platform/joystick.c`) and
`Joystick added with name`. So one-shot diagnostics were added instead of a
guess-fix; read `julius-log.txt` after a hardware run:

- No `Joystick added` line at all → the SDL driver never enumerated the
  controller; everything gamepad-side is dead, not just the C-stick.
- `Game controller found...` present → the GameController auto-mapping path
  ran; on n3ds the synthetic GUID has no database mapping, so every binding
  lookup fails and the model ends up with zero actions — the fix for that
  case is to open the raw joystick on `__3DS__` instead (as the diagnostics
  will confirm).
- `3DS joystick axis 2/3 first event` / `significant deflection` missing →
  the driver delivers no C-stick events; the circle-pad axes (0/1) lines
  show whether the other stick works.
- `3DS map scroll active` → the stick reached the scroll pipeline; a still
  dead map then means the failure is downstream of `translate_map_scrolling`.
- `3DS map scroll blocked by window` → stick input arrived while the current
  window is not a map window (`window_has_map_scrolling()`), i.e. the game
  was not in a city-family window when the stick was moved.

The diagnostics live in `platform_joystick_handle_axis()`
(src/platform/joystick.c) and `translate_map_scrolling()`
(src/input/joystick.c), both `__3DS__`-only and one-shot, so they cost
nothing once fired.

## Console model and CPU budget

The port detects the console at runtime instead of shipping per-model builds. `platform_is_new_3ds()` in [src/platform/3ds/3ds.c](src/platform/3ds/3ds.c) calls libctru's `APT_CheckNew3DS()` (apt:srvrd) once and caches the result; on the New 3DS family it then grants the app a 100% CPU time budget with `APT_SetAppCpuTimeLimit()` and reads the granted value back with `APT_GetAppCpuTimeLimit()`. The Old 3DS and Old 2DS are left on the system default. Detection failures are non-fatal: they log and fall back to the original-model behavior.

```
Console: New 3DS family, CPU time limit 100%
```

is written to the startup log alongside the memory figures, so a hardware run reports which model and budget were actually in effect.

The CPU time limit is a **percentage of each vblank**, not a clock override, so it only buys headroom where the CPU can use it. Raising it raises what fits inside a 60 Hz frame, which is relevant to the unresolved cursor-smoothness question above rather than being a guaranteed speedup by itself.

Two things follow from how the simulation is paced, and both matter when reading hardware results:

- `game_speed_get_elapsed_ticks()` in [src/game/speed.c](src/game/speed.c) derives the number of ticks from **elapsed wall-clock time**, not from frame count. At the normal 10%--100% speeds only about one tick per frame is needed, so the per-frame cap never engages there. It only matters at the hyper speeds (200%--500%), where a single frame owes 8--33 ticks.
- The render loop is vblank-paced, so a frame that exhausts its CPU budget waits for the next vblank to present. Extra ticks per frame help only while the CPU budget is the thing that is saturated.

`MAX_TICKS_PER_FRAME` (engine default 20) bounds how much backlog one frame clears; the engine supplies it through a weak `platform_get_max_ticks_per_frame()` so a port can raise it without touching `game/speed.c`. The 3DS port doubles it to 40 on the New 3DS family and keeps 20 elsewhere, because on the older models running further past a tick's cost overruns the vblank and makes the game run slower rather than faster.

## Memory and shutdown

The 3DS title requests 64 MiB normal system mode and 124 MiB extended mode in the CIA packaging settings. libctru's default heap setup could request one contiguous allocation larger than the normal heap's addressable window and break before `main()`. [src/platform/3ds/3ds.c](src/platform/3ds/3ds.c) supplies `__system_allocateHeaps()` to respect the 96 MiB normal-heap virtual window (leaving 4 MiB slack), use the remaining granted memory for the linear heap, and retry with smaller normal-heap allocations if needed. The decoded game graphics need roughly 50 MiB of normal heap, plus a ~4 MiB external-bitmap cache (see the lazy I/O notes above); the SDL software path needs comparatively little linear memory.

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

## Bottom-screen UI

The bottom screen renders a custom HUD (see `src/platform/3ds/bottom_screen.c`)
instead of the desktop sidebar/top menu. Compositing: each frame, `draw_content()`
saves the shared game-canvas region (0,0,320,240), black-fills it, draws the
marble backdrop plus UI using normal engine primitives, copies that region into
the bottom SDL texture, and restores the canvas. The whole screen repaints on
every `render_pending` tick, so bottom-screen widgets must never rely on
"unchanged since last frame" caching (the minimap is drawn with `force=1`).

### Touch conventions

- In city mode only `touchId == 1` (the bottom stylus) is consumed here; the top
  screen keeps map interaction.
- The N3DS SDL driver resets touch coordinates to (0, 0) before sending
  touch-up, so taps are decided at FINGERDOWN and FINGERMOTION carries the
  live position; `touch_last_x/y` records it. Activation happens at FINGERUP
  and **only fires when the finger left the screen still over the target it
  pressed** — every activation site (city buttons, dialog buttons, menu bar,
  main-menu buttons, message list, file dialog) re-hit-tests the remembered
  release position. This is global behaviour for all touch buttons.
- Button hit indices are 1-based in the touch layer (0 = "no button").
- Modal panels (menu dropdowns, the message list, the file dialog) get an
  early branch in `n3ds_bottom_screen_handle_touch()` that consumes every
  event; scrolling uses drag with a ~6px threshold so small movements do not
  steal taps. Branch order matters: file dialog first, then message list,
  then dropdown, then the normal city/menu path.
- **Press feedback and sound**: every bottom-screen button animates with the
  desktop `image_button` convention — the `+2` frame while held — and plays
  `SOUND_EFFECT_ICON` on *release* (activation), never on press. Held state
  is tracked per surface (`pressed_button` for city/dialog buttons,
  `message_list_pressed_button`, `fd_pressed_button`/`fd_pressed_arrow`);
  clear it on FINGERUP and when a drag starts. The scrollbar widget draws its
  own arrows, so a pressed arrow is a `+2` frame overlaid on top
  (`ok_cancel_base + 10/14`).

### Porting desktop windows

Three integration patterns, all already used by ported windows:

1. **Modal bottom panel** (message list, file dialog): the content lives entirely in
   `bottom_screen.c` as state + draw + touch handling. Do *not* push a
   `WINDOW_*` window; the window queue is a 3-slot ring (`MAX_QUEUE`) and
   desktop handlers that call `window_go_back()` assume specific stack layout.
   Keeping the city window current avoids all stack bookkeeping. A panel that
   can also open over the main menu (the file dialog) draws as its own
   top-level branch in `draw_content()` before the menu branch.
2. **Window wrapper** (popup and plain-message dialogs): the desktop window is
   still shown, but with a `bottom_screen` flag. When
   `n3ds_bottom_screen_show_*_dialog()` succeeds, the window's
   draw_background/draw_foreground early-return and `handle_input` only honors
   back/enter; `close()` calls the bottom-screen hide function. If resources
   are unavailable the window falls back to normal top-screen rendering.
3. **Window wrapper with a shared bottom-screen panel** (city message popup):
   pattern 2, but the content is drawn by a panel that other ported windows
   reuse. See the next section for what this costs.

Menu items opened from the bottom dropdowns go through
`widget_top_menu_click()`, which pushes `WINDOW_TOP_MENU` first so handlers
that `window_go_back()` to dismiss the menu behave exactly as on desktop, then
pops it again if a toggle-style handler left it current.

The file dialog is the worked example of pattern 1 with two entry points:
`n3ds_bottom_screen_show_file_dialog(FILE_DIALOG_LOAD/SAVE/DELETE)` mirrors
`window/file_dialog.c` for the saved-game type only — engine keyboard capture
for the name field, `dir_find_files_with_extension
("sav")` for the list, and the desktop's `get_chosen_filename()` logic with
UTF-8 conversions. The name field uses the **deferred** capture pattern (the
same one the new-career dialog's input box uses): a tap calls
`keyboard_start_capture_deferred()` to prepare the capture and set the
initial-text hint, and `n3ds_bottom_screen_render()` launches the system
keyboard with `keyboard_resume_capture()` only after the dialog has been
redrawn. Calling `keyboard_start_capture()` directly from the touch handler
opened the modal keyboard before the freshly drawn dialog settled, and the
keyboard came up without the already-entered name. It is intercepted from both `top_menu.c` (File menu items)
and `main_menu.c` (Load Game button and load hotkey), each falling back to the
desktop window when the bottom screen is unavailable. Opened from the main
menu it records `fd_opened_from_menu` so cancelling restores the menu buttons
and a successful load calls `window_city_show()`; opened in the city it just
redraws. The 2-block name field matches the desktop input box — a 1-block
`inner_panel_draw` renders no bottom bevel row and looks cut off.

**Stale menu callback after loading a save.** The FINGERUP dispatcher checks
`menu_callback` before city buttons. A city entered while a main-menu callback
is still registered (the load-save flow) routed its first taps to the menu
handler — one tap silently dead, another firing the quit dialog.
`n3ds_bottom_screen_show_city()` now clears `menu_visible`, `menu_callback`,
and the button state; any new mode that takes over the bottom screen from the
menu must do the same.

**Panels need a render keep-alive for non-touch updates.** The bottom screen
only repaints on `render_pending`. Keyboard-typed text and the 500ms "file
does not exist" title expire without touch events, so
`n3ds_bottom_screen_render()` forces repaints while the file dialog captures
the keyboard or its message timer is active.

**City control buttons need a game-state refresh, not just touch.** The city
bottom screen's buttons mirror live game state — the cancel/undo button is
only enabled when a construction is active or an undo is available, build
categories dim when they have no buildings, the messages badge counts. That
state also changes from **top-screen** input with no bottom-screen touch: for
example right-clicking (the B button) to cancel a build tool calls
`building_construction_cancel()` + `window_request_refresh()`. Because the
bottom screen normally ignores non-touch events, the grid kept its stale
enabled/pressed frames. The fix is in the city window's `draw_background`,
which the engine only calls when the window is invalidated (i.e. when game
state changed): it now calls `n3ds_bottom_screen_refresh_city()` after
`show_city()`, so any invalidation repaints the control panel. Top-screen
input therefore keeps the grid in sync without polling every frame.

**Modals must occupy the window stack so the city pauses.** The engine pauses
the city as a side effect of the window stack: `game_speed_get_elapsed_ticks()`
in [src/game/speed.c](src/game/speed.c) returns ticks only when
`window_get_id()` is a city-family window (`WINDOW_CITY`, `WINDOW_CITY_MILITARY`,
build/overlay menus); any other current window means no ticks. The message
dialog always worked because it is the real `WINDOW_MESSAGE_DIALOG` and only
stubs its *top-screen* draw on 3DS. The bottom-screen load/save/delete file
dialog originally never pushed a window, so `window_get_id()` stayed
`WINDOW_CITY` and the city kept ticking behind the open dialog.

The file dialog now hijacks the standard flow: `window_file_dialog_show_bottom()`
(in [src/window/file_dialog.c](src/window/file_dialog.c)) pushes the real
`WINDOW_FILE_DIALOG` with `data.bottom_screen` set, so its `draw_foreground`
and `handle_input` early-return on the top screen (the city shows underneath via
`window_draw_underlying_window`) while the window stack still reports a modal —
pausing the city exactly like the desktop. The bottom screen
(`n3ds_bottom_screen_show_file_dialog`) pushes that window when it opens and
`fd_close` pops it via `window_file_dialog_close_bottom()` (guarded so a
load/save that already switched windows is a no-op). Top-screen back/enter maps
to the dialog's cancel.

One trap this exposed: while the file-dialog window is on top, the engine's
`window_draw_underlying_window` redraws the city behind it, which runs the
city's `draw_background` → `sync_bottom_screen_city`. That saw the city as not
current and called `n3ds_bottom_screen_hide_city()`, tearing the modal down on
its first frame. `sync_bottom_screen_city` now skips the hide while
`n3ds_bottom_screen_has_modal()` is true, so a paused city behind the modal
keeps its state.

**Remaining unification work.** This is the lifecycle/pause half of hijacking
the flow. The bottom-screen file dialog still keeps its *own* copy of the
dialog state and game logic (`fd_typed`, `fd_list`, `fd_ok`,
`fd_chosen_filename`, `fd_select_row`, ...) parallel to
`window/file_dialog.c`, which can drift from the desktop dialog. The follow-up
is to make `window/file_dialog.c` the single owner of state and actions and
have the bottom screen be a pure renderer + touch adapter that reads/calls the
engine's dialog through a small public API — mirroring how the message dialog
passes its data to the bottom screen and calls back into its button handlers.

**The top-menu dropdown now hijacks the flow too.** On desktop the top menu is
its own window (`WINDOW_TOP_MENU`, shown by `top_menu_window_show`), so opening
a dropdown pauses the city. The bottom screen originally tracked its dropdown
with a local `open_menu` flag and pushed no window, so the city kept running.
It now routes through the real window: opening a dropdown calls
`widget_top_menu_open_bottom(menu_id)` (pushes `WINDOW_TOP_MENU` in
bottom-screen mode — `draw_foreground`/`handle_input` early-return on the top
screen, the dropdown is drawn on the bottom screen from the engine's own menu
data via `widget_top_menu_item_info`), and closing calls
`widget_top_menu_close_bottom()`. Item activation reuses the desktop
`widget_top_menu_click` verbatim (close the bottom window first, then let the
desktop logic push its own menu window, run the handler, and pop), so every
menu item behaves exactly as on desktop.

Two interactions this required:
- **File-dialog open from the dropdown** must not leave the menu window
  underneath. The top-menu handlers now call
  `n3ds_bottom_screen_show_file_dialog_bottom()`, which pops the current
  `WINDOW_TOP_MENU` before opening the bottom-screen file dialog (mirroring the
  desktop handler's `window_go_back()`). The main-menu Load path keeps using
  the plain `n3ds_bottom_screen_show_file_dialog()` (no menu window to pop).
- **`sync_bottom_screen_city`** must not call `hide_city` while a bottom-screen
  overlay is over the city, because the overlay window's underlying redraw runs
  the city's `draw_background`. `n3ds_bottom_screen_has_modal()` now covers
  both the file dialog and the open dropdown.

**Next instance of the same pattern:** the bottom-screen message list
(`n3ds_bottom_screen_show_message_list`) is also rendered outside the window
system, so like the file dialog before this fix it does not pause the city; on
desktop it is the real `WINDOW_MESSAGE_LIST`. Converting it should follow the
same hijack (push the real window, re-route rendering to the bottom screen,
guard `sync_bottom_screen_city`).

### Porting the city message popup

What the city message popup turned out to be, and the constraints found while
porting it. Recorded here because most of it is not visible from the code.

**It is not a window of its own.** The debt/bailout messages look like they
should have a dedicated dialog, but `emperor.c` posts them with
`city_message_post(1, ...)`, which flows through `show_message_popup()` into the
shared `WINDOW_MESSAGE_DIALOG`
([src/window/message_dialog.c](src/window/message_dialog.c)). The same window
renders fire/riot/collapse messages, population milestones, Caesar's requests,
and every other city message. Porting it therefore ports all of them at once.
The `1` argument is `use_popup`: when the city is current it shows immediately,
otherwise the message is enqueued and popped later by
`city_message_process_queue()` from the city window's draw.

**Its content is richer than the dialogs already ported.** Before choosing a
pattern, check which of these the target message actually uses:

- A title, subtitle, and a picture whose offset comes from the language file
  (`msg->title`, `msg->subtitle`, `msg->image`), positioned by
  `outer_panel_draw` from `msg->x/y/width_blocks`.
- A body of **rich text**, not plain text. See below.
- An optional **video** (`.smk`, from `msg->video.text`), played on the top
  screen via `video_start()`. Popups with video take a completely separate
  draw path (`draw_background_video`/`draw_foreground_video`).
- Up to three buttons: an advisor button (bottom-left, selected by
  `get_advisor_button()` from the message's advisor), a "go to problem" button
  (only for `MESSAGE_TYPE_DISASTER`/`MESSAGE_TYPE_INVASION`), and a close
  button (bottom-right).

**Message bodies are rich text.** Handing them to the plain text renderer prints
the markup literally. The codes, read out of `rich_text.c`'s parser:

| Code | Meaning |
| --- | --- |
| `@G<id>` | inline picture from `GROUP_MESSAGE_IMAGES` |
| `@P` | paragraph break (indented next line) |
| `@L` | plain line break |
| `@<id>` | hyperlink to another message; the following words become the link |

The bottom screen draws the body with the `rich_text` module itself, so every
code works as on desktop: inline pictures, paragraph indent, both break codes
(`@L` forces a break like `@P` but without the indent), and hyperlinks. The
body is copied into `message_text_buffer` verbatim — an earlier version
stripped the codes for the plain text renderer and lost the picture and the
links; re-implementing the parser was the wrong turn, the module is the
parser. `n3ds_bottom_screen_show_message_dialog()` pairs the fonts the way
the desktop dialog does (`rich_text_set_fonts(FONT_MEDIUM_WHITE,
FONT_NORMAL_RED, 5)`: white body, red links, giving the same 16px line pitch
the scroll steps use) and each draw records the visible lines' link rects for
the touch hit test.

**Following a link** (`dialog_message_follow_link()`) mirrors the desktop
handler: `lang_get_message()` the linked id and swap in its title and body;
the date, advisor and message parameters stay with the original message. No
history/back stack — the desktop message dialog only shows a back button for
the manual, and the bottom dialog has none either. The desktop window's own
`data.text_id` intentionally goes stale; its draw and input paths return
early in bottom-screen mode, so nothing reads it.

One engine adjustment was needed for the scaled fonts: `rich_text.c` measured
and advanced glyphs at their raw bitmap width, but `FONT_MEDIUM_*` squeezes
the bitmaps on the x axis. Both `get_word_width()` and `draw_line()` now run
the width through the font definition's `x_scale_percent` (rounded like the
pre-scaled glyph cache in `image.c`), so wrapping and pen advance match what
gets drawn. Unscaled fonts are unaffected (100%).

**The button set is the part that is easy to get wrong.** The first attempt
reused the quit/text dialog chrome, which draws a single centered OK button.
The message dialog's real layout is the message list's: advisor/help icon
bottom-left, close icon bottom-right. `n3ds_bottom_screen_show_message_dialog()`
sets `dialog_message_mode`, which selects the message branch of
`draw_quit_dialog()` and a separate hit test in `quit_dialog_button_at()`, using
the message list's `MSG_HELP_X`, `MSG_CLOSE_X`, and `MSG_BTN_Y`. The date is
drawn above the body with `lang_text_draw_month_year_max_width`.

Two consequences worth remembering for the next dialog ported this way:

- A dialog with two explicit buttons must not use the text dialog's
  "tap anywhere dismisses" rule; `quit_dialog_button_at()` returns 0 outside
  the buttons.
- `message_dialog_advisor_image_id()` mirrors `get_advisor_button()`, so a
  message with no advisor falls back to the help icon, as on the desktop.

**Advisor taps are only partly wired.** Tapping the advisor follows
`button_advisor()`: it opens that advisor screen, or the city view if none is
available. A message with no advisor does nothing. The desktop opens the help
dialog there, but that dialog reuses `WINDOW_MESSAGE_DIALOG`, so showing it
while a message popup is current would clobber the window stack (see the
`MAX_QUEUE` note above). Wiring it needs close-then-open, not a direct call.

**Closing returns to the message list.** On desktop the list window stays
underneath the dialog, so `window_go_back()` lands back on it. The bottom
screen emulates that with a `message_list_reopen` flag: tapping a list row or
its help button sets it, and `n3ds_bottom_screen_show_city()` consumes it to
reopen the list (scroll position and all) instead of returning to city
controls. The list's own close button, and returning to the main menu, clear
it. Only *closing* the dialog returns to the list: the advisor button and the
go-to-problem bell clear the flag first, because on desktop those close every
dialog — the advisor window's back handler calls `window_city_show()`
directly, and the bell jumps straight to the city.

**The "go to problem" bell.** Disaster and invasion messages carry the
desktop dialog's bell button (`image_button_go_to_problem`,
`GROUP_SIDEBAR_BUTTONS` id 52). The bottom screen shows it by receiving the
message's `text_id` and `param1`/`param2` — the desktop's `data.text_id` and
`player_message` — and deciding exactly like `button_go_to_problem()`:
disaster messages carry the target grid offset in `param2`, invasion messages
derive it via `formation_grid_offset_for_invasion(param1)`, bounded by the
desktop's 26244 map-size sanity check. The bell draws in the panel just below
the date row with its small ellipsized blurb beside it (the desktop's lang
12/1 line), and pushes the body down one row when present (the scrollbar's
visible-line count shrinks to match); tapping it dismisses the dialog to the
city — clearing `message_list_reopen`, like the advisor — and calls
`city_view_go_to_grid_offset()`. Following a rich-text link re-evaluates the
bell against the new message's type, as on desktop.

**Video is not played for message popups on the 3DS.** The dialog renders on
the bottom screen, whose draw path returns before `video_draw`, so a clip would
never be shown — yet `video_start()` still read and decoded the whole `.smk`
from the SD card and installed a custom music player for the clip's audio,
freezing the game for several seconds (audio thread kept running, then the tick
backlog caught up) the first time such a message posted. `init()` in
`window/message_dialog.c` now forces `data.show_video = 0` on `__3DS__`, and
`has_video()` in `city/message.c` returns 0 there so the normal message sound
plays instead of the clip's audio. Mission intro/victory video is a separate
path and is unchanged.

**Lesson for the next port:** the reference layout matters more than the
chrome. Reusing an existing dialog's look is faster but silently changes the
button set and positioning; check the desktop window's `draw_foreground()` for
which buttons it actually draws before picking a chrome.

### Reference template: the message list

`draw_message_list()` is the model for new bottom-screen dialogs:

- **Layout constants first** (`MSG_*` defines at the section top), coordinates
  from an approved mockup; document panel bounds, e.g.
  `(9,36) -> (271,196) = 262x160`.
- **Chrome from engine primitives**: `outer_panel_draw` for the frame,
  `inner_panel_draw`-composed sunken list, `scrollbar_type` + `scrollbar_draw`
  for the scroll widget (arrows + knob, same images/math as desktop),
  `GROUP_CONTEXT_ICONS` for help/close buttons.
- **Non-tile-aligned panel widths**: do not clip `inner_panel_draw` (it slices
  the bevel gradients). Assemble instead: draw the body, cover the body's end
  bevel with flat interior tiles, then draw the edge band shifted so its
  highlight completes exactly at the target edge. Band ids cycle with
  `(7*(yy-1)) % 35` to mirror `inner_panel_draw`'s `image_y` wrap.
- **Text**: dialog titles that must fit a fixed band (e.g. above a name
  field) draw at `FONT_NORMAL_BLACK` directly — `bottom_title_draw()` only
  downshifts when the *large* font overflows, so a short "Loading a city"
  stays large and collides with the panel below. Body/list/footer text uses
  `FONT_SMALL_PLAIN` with explicit `COLOR_*` tints — the small font has no
  color variants, so pass the color (`lang_text_draw_colored`, `text_draw`,
  ...). When the desktop window uses an *image* font (the file dialog's row
  list uses `FONT_NORMAL_GREEN`, white when focused), copy those font enums
  instead of guessing tints; the green is baked into the glyph graphics and
  has no color-constant equivalent.
- **Row highlighting**: two options — the message list tints pressed rows red
  (`COLOR_FONT_RED`) with small-font text; the file dialog copies the desktop
  font swap (green rows, `FONT_NORMAL_WHITE` for the touched row, 11px normal
  font in 16px rows).
- **Numbers/badges**: white glyph with a black pass offset `(+1,+1)` drawn
  first (down-right shadow).
- **State hygiene**: the show function initializes from game state
  (`city_message_sort_and_compact`, stored scroll position); `hide_city` and
  any mode change must clear the panel's state flags.

Checklist for a new window: pick a pattern above; check which buttons the
desktop window's `draw_foreground()` actually draws (the chrome you reuse decides
this, and reusing the wrong one is the easiest mistake to make); add state +
layout constants; draw last in the city content (modals paint over buttons);
add the modal touch branch; wire the existing action (button/menu item) to the
new show function; give every button a pressed frame and a release click; add
a render keep-alive if anything on screen can change without a touch; verify
window-stack behaviour after close by re-opening a different menu afterwards,
and re-entering the city from the main menu.

### Scaled font for denser bottom-screen text

`FONT_MEDIUM_GREEN` is a width-squeezed `FONT_NORMAL_GREEN` for fitting more
text into bottom-screen dialogs. It reuses the green font's existing glyph
bitmaps (no new assets): the `font_definition` points at the same
`image_offset` (1072) as `FONT_NORMAL_GREEN` but scales the *glyphs* only —
`x_scale_percent` 90, `y_scale_percent` 100, base `line_height` (11). The
inter-glyph spacing is deliberately **not** scaled: `space_width` 5 (vs 6) and
`letter_spacing` +1 (vs 0), so squeezed glyphs keep normal-looking tracking.
Squeezing spacing along with the glyphs made the text clump and hard to read;
the bottom screen scrolls vertically but is width-constrained, so only glyph
width needed shrinking — full-height letters stay legible while more
characters fit per line. The x/y scale percents in the font definition are the
*single* source of truth: `draw_scaled_letter()` reads them from
`font_definition_for(FONT_MEDIUM_GREEN)` instead of keeping its own defines,
so draw and layout can never drift out of sync (an earlier split between a
`MEDIUM_GREEN_X_SCALE` define and the definition's percent made raising one
without the other overlap glyphs into their neighbours' advances).

- `font_definition` gained `x_scale_percent`/`y_scale_percent` fields (100 for
  every existing font, so desktop rendering is unchanged). Scaled size =
  base * scale / 100, per axis.
- [src/graphics/image.c](src/graphics/image.c) `image_draw_letter` renders
  `FONT_MEDIUM_GREEN` via a new `draw_scaled_letter`. 3DS-only.
- [src/graphics/text.c](src/graphics/text.c) scales glyph advance by
  `x_scale_percent` and height by `y_scale_percent` when measuring and
  positioning, so layout matches the drawn size. `text_draw_multiline` keeps
  its 11px line floor only for fully unscaled fonts; a scaled font's
  `line_height` is honoured as-is.

**How `draw_scaled_letter` works.** Glyph data in `main_data` is **not** always
raw pixels. `convert_image()` in [src/core/image.c](src/core/image.c) honours
each glyph's `is_fully_compressed` flag: raw glyphs are expanded to 32-bit
`color_t` via `to_32_bit()`, but compressed glyphs (the majority of the green
font's Latin glyphs in `c3_north`) are stored as an RLE stream — a control
value per run, `255` meaning "skip the next N transparent pixels", otherwise N
concrete 32-bit pixels — exactly the format `draw_compressed()` consumes. An
earlier version of `draw_scaled_letter` assumed raw pixels for everything,
which rendered RLE glyphs as colored garbage (the "blue smears" seen in
Azahar screenshots).

`draw_scaled_letter` therefore first decodes the glyph into a stack pixel grid
(`MEDIUM_GREEN_MAX_PIXELS`, generous for all font glyphs), walking the RLE the
same way `draw_compressed()` does, then downscales that grid. It does **not**
copy source pixel colors: the green font's glyphs are embossed patches (dark
stroke + light highlight + panel-colored background baked in), and copying or
thresholding their colors at this scale turns to mush. Instead each output
pixel is decided by **stroke coverage**, computed with fractional overlap on
**both axes**: the output pixel's footprint in source space generally covers
part of several source rows and columns, so each source pixel contributes its
overlapping *area* (in 1/16-pixel units) rather than a whole-pixel count. The
dark-pixel area fraction (dark = weighted luminance `(3R+6G+B)/10` below
`MEDIUM_GREEN_STROKE_LUMA_MAX`) becomes a 0–256 alpha, and the stroke color
`MEDIUM_GREEN_STROKE_COLOR` (`0x180800`) is blended over the pixel already on
screen with the engine's `MIX_RB`/`MIX_G` macros — real alpha anti-aliasing
that works over any dialog background and smooths diagonals on both axes.
Coverage below 1/16 is dropped so faint AA haze doesn't accumulate on the
panel; blocks with no dark pixels stay untouched. Before blending, the
coverage is gamma-curved (γ 0.75, `MEDIUM_GREEN_GAMMA` lookup indexed by
alpha/16) so mid-tone edge pixels darken toward the stroke — smoother,
bolder-looking letter edges than linear blending, with solid cores unchanged.

**Rejected alternatives.** (1) GPU textured-quad scaling with
`SDL_SCALEMODE_LINEAR`: the 3DS SDL driver renders into a *software*
framebuffer — there is no accelerated renderer or glyph atlas texture for UI
to hook into. (2) Pure bilinear glyph sampling (the software equivalent of
bilinear filtering): prototyped offline against real glyph data and rejected
— at these scales 1px stems thin to hairlines and break apart, the same
failure mode bilinear has below ~0.65x on GPU. Area coverage + γ preserves
stroke integrity while still smoothing edges.

**What did NOT work (and why).** Four failed approaches preceded the coverage
renderer:

1. **Two-tone with highlight pass**: painting a light `0xe7cfad` at +1,+1
   under a dark `0x180800` stroke, matching the normal green font's 1:1
   rendering. At 60% scale the highlight overlapped the stroke and bled past
   the glyph box, producing dark smears.
2. **Solid dark fill (`0x180800`)**: copying the transparency check but
   painting a uniform color for every non-transparent pixel. The glyphs' baked
   backgrounds are mostly non-transparent, so every block lit up.
3. **Nearest-neighbour / any-set-pixel sampling of the raw stored data**:
   nearest-neighbour drops strokes at this scale, and "any non-transparent
   pixel in the block" lit nearly everything (the patches are mostly opaque),
   producing bold blobs — and, because ~70% of the green glyphs are RLE-stored,
   literal garbage when read as pixels.
4. **Assuming `main_data` holds only expanded pixels**: the earlier doc claim
   that `convert_images()` decompresses everything is false; `is_fully_compressed`
   glyphs stay RLE. Any renderer for font glyphs must handle both forms.

The key insight was tracing the actual render path: the normal
FONT_NORMAL_GREEN path splits on `is_fully_compressed` (`draw_compressed` vs
`draw_uncompressed`), and the scaled path must decode both forms before any
downscaling. Glyph structure (stroke/highlight/background colors, per-glyph
widths from 4 to 15, ~70% RLE) was verified offline by decoding
`c3_north.sg2`/`c3_north.555` with a host-side script.

**Scale factor and tuning.** `MEDIUM_GREEN_X_SCALE`/`MEDIUM_GREEN_Y_SCALE` at
the top of the `DEFINITIONS_*` tables in [src/graphics/font.c](src/graphics/font.c)
are the single source of truth — all eight tables' `FONT_MEDIUM_GREEN` rows
use them, and `draw_scaled_letter()` plus the text pipeline's measurement both
read the resulting definition values, so there is no second knob to keep in
sync. The font squeezes width only
(90% x, 100% y): glyph patches of ~9×11 become ~8×11 output pixels, and the
coverage renderer keeps letters legible by blending solid stroke color per the
block's dark-pixel coverage instead of resampling the embossed colors.
`MEDIUM_GREEN_STROKE_LUMA_MAX` trades stroke weight for detail if it ever
proves too thin/heavy on hardware, and the 1/16 alpha floor keeps the AA from
hazing over lighter panels. Uniform scales (60%, 70%, 80% on both axes) were
tried first and proved too small on hardware — vertical space is scrollable,
so only width needed squeezing. The file dialog's row count
(`FD_ROWS`/`FD_ROW_H` in `bottom_screen.c`) must be adjusted whenever the
scale changes so rows still fit the 128px list panel.

**Rollout status.** The font is fixed green and untinted, so it only fits
green, untinted text — not the white/red-tinted message-list rows or the
black/white dialog bodies (those would need medium black/white/red variants
first). First application: the **file dialog list** now uses `FONT_MEDIUM_GREEN`
rows (`FD_ROW_H` 11, `FD_ROWS` 11, decoupled from the 8-block `FD_PANEL_BLOCKS`
sunken panel), fitting 11 readable rows with full-height, normally-tracked
letters. The focused row is still
`FONT_NORMAL_WHITE` (full size) as a highlight, since there is no scaled white.
Converting the remaining dialogs — and adding scaled tinted variants if needed —
is the next pass, best tuned against the emulator.

## Debugging and known caveats

- Normal logs are available as `julius-log.txt` in the game data folder. The 3DS startup log includes detected screen dimensions, resource memory, SDL driver, and whether DSP firmware was found.
- Use the CIA for installed-title hardware testing and the 3DSX for Homebrew Launcher testing. The trace 3DSX is only for shutdown investigations.
- A prior Rosalina debugging attempt attached to a suspended background process and froze the console. For live debugging, use Rosalina's “Force-debug next application at launch” with a fresh launch; do not attach to an already-suspended background instance.
- Azahar 2127.1.1 did not correctly composite the 800-pixel wide framebuffer; this was addressed upstream in azahar-emu/azahar#2976. Azahar 2128.0-alpha1 was used for subsequent emulator checks. Azahar pauses rendering when unfocused and does not accept the synthetic input used in earlier tests, so foreground it before evaluating frame pacing or controls.
- The remaining user-reported issue is cursor smoothness. The dead-zone fix is confirmed working on hardware; no current frame-rate measurement has established whether the remaining roughness comes from dropped frames, input sampling, or cursor acceleration.
- The city message popup port has not been checked on hardware or in the emulator. Its layout was reasoned from the message-list constants rather than seen rendered, so verify the button positions, the date line and the go-to-problem bell against the HUD mockup. Open item on that dialog: the no-advisor case is inert (see the porting section). Message-popover video is intentionally not started on the 3DS (it never drew, and `video_start` stalled the game), so those messages play their normal sound instead.
- The time-limit/survival readout (`draw_time_left()` in `window/city.c`) sits flush at the top of the 3DS top screen (label y=0) because there is no top-menu bar there; desktop keeps it at y=25.
- Sunken panels drawn below y=0 content: a panel only gets its bottom bevel row when it is 2+ blocks tall (`inner_panel_draw` renders the bottom band on the last row, and 1-block panels render only the top). Keep name fields and similar inputs at 2 blocks like the desktop input box.
- Shutdown path audited against the home-menu audio-hiccup report: the startup/warmup commits (file-cache warmup, external bitmap cache, loading-bar phases) only touch startup and added nothing to the exit path. Two hygiene fixes landed instead: `sound_device_close()` now halts and frees the music before `Mix_CloseAudio` (it previously left a playing `Mix_Music` to the backend's internal close order), and `game_exit()` stops audio before the settings/config SD writes so the mixer thread and DSP are silent as early as possible. `teardown()` now logs per-phase millisecond breadcrumbs to `julius-log.txt` on 3DS (`teardown: <phase> done (+N ms)`) so a hardware run shows where the exit spends its time. If hiccups persist after these, the remaining suspect is the DSP hand-over: when the app is closed from the HOME menu, `aptDspCancel()` makes `ndspExit()` skip `ndspFinalize()` (the documented hang mitigation), leaving the DSP component loaded for the next app; the breadcrumbs plus `platform_prepare_exit`'s DSP log line are what to check next.
- HOME suspend/resume verified clean on hardware with the trace build (2026-12-22): `ON_SUSPEND` -> ndsp sleep handshake (~0.55 s, DSP acks) -> `ON_SLEEP` -> `GSPGPU_ReleaseRight` -> suspend wait; on return `GSPGPU_AcquireRight` -> `ON_RESTORE` -> `ON_WAKEUP`; shutdown closes audio in ~276 ms with `ndspExit` at 22 ms (no hang). The black frame during the HOME transition and the black suspend preview coincide with the GSP right release inside libctru's sleep hook (and the wide-screen mode was experimentally ruled out with a no-wide build) — they are system hand-off behavior, not app code; no libctru API exists for an app to provide a suspend preview image.
- Hardware audio distortion: the 3DS speaker/amp stage distorts on the hot-mastered recordings near full scale, and the hardware output gain is not adjustable in software. The SDL n3ds audio backend is a clean S16->PCM16 passthrough at the DSP's native 22050 Hz (no resample, gain 1.0), and every track — menu/loading intro included — goes through `play_track()` in `sound/music.c`, which applies the music setting at playback, so the setting is never ignored; the setup/intro recording is simply mastered hotter than the city tracks. The mitigation is an output headroom in `sound_device.c` (`N3DS_AUDIO_HEADROOM_PERCENT`, 60): on `__3DS__` only, `Mix_MasterVolume` scales the channel mix and `sound_device_set_music_volume()`/the hooked video-music stream scale likewise, so the per-category sliders keep their meaning (a 60% music setting plays at ~36% effective). If a track still distorts, lower the constant rather than touching defaults. Sound Settings (Options > Sound) is reachable on hardware: touches outside the bottom-screen UI are forwarded as touchpad input to the top-screen windows.
- Analog-stick activation issues (first left-stick press ignored, C-stick needing 10-20 s of trying) are emulator-dominant: barely present on hardware, severe in the emulator. The engine pipeline is trace-verified clean on hardware, so the remaining suspect is the layer below us: Azahar's HID emulation of `hidCircleRead`/`hidCstickRead` feeding the patched SDL n3ds driver, whose 20-raw-unit radial dead-zone and x204.8 rescale are calibrated for real sticks. The dead-zone is the one app-adjacent knob: it is read lazily from the `SDL_N3DS_AXIS_DEADZONE` hint (clamped 0..160, default 20) and can be set from `init_sdl()` before `SDL_Init` without rebuilding SDL — but setting it to 0 reintroduces the hardware cursor drift it exists to fix, so it stays off unless explicitly tested for.
