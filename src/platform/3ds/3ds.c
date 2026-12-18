#include "3ds.h"
#include "3ds_trace.h"

#include "game/speed.h"
#include "graphics/screen.h"
#include "input/mouse.h"
#include "input/touch.h"
#include "game/system.h"

#include <3ds.h>
#include "SDL.h"

/*
 * The top panel is physically 800x240. Stereoscopic 3D splits that into two
 * 400x240 images; libctru's wide mode uses all 800 columns for a single image,
 * with scanlines half as tall as usual. We enable it (see SDL_N3DS_WIDE_SCREEN
 * in platform/julius.c) and map the 800x480 logical canvas onto it with a
 * horizontal scale of 1 and a vertical scale of 0.5, which is exactly what the
 * scanlines do anyway. The result is the same picture as the old 400x240 narrow
 * mode, but with twice the real horizontal detail.
 *
 * The Old 2DS cannot do wide mode, so the SDL driver falls back to 400x240 and
 * platform/screen.c uses a uniform 0.5 scale there instead.
 */

/*
 * Memory layout.
 *
 * libctru splits the process' APPLICATION memory between the normal heap and
 * the linear (GPU/DSP accessible) heap. Its default allocator gives the normal
 * heap everything that the linear heap does not want, but the normal heap has
 * to be one contiguous allocation inside the 96 MiB virtual window that starts
 * at OS_HEAP_AREA_BEGIN. A 124 MiB title therefore asks the kernel for ~114
 * MiB in a single svcControlMemory call, which cannot fit in that window: the
 * call fails and libctru calls svcBreak(USERBREAK_PANIC) before main runs.
 *
 * So we provide our own allocator (libctru's is weak) that clamps the normal
 * heap to the virtual window and keeps the linear heap small on purpose:
 * image_init() needs ~50 MiB of normal mallocs for the decoded .555 sprite
 * data, while SDL's n3ds driver never uploads GPU textures -- it blits a
 * software framebuffer -- so the only linear users are the four framebuffers
 * (~1.4 MiB) and the audio mixing buffers (~12 KiB).
 *
 * This runs before newlib is initialised, so it must not allocate or log.
 */
#define HEAP_VIRTUAL_SIZE (OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN) // 96 MiB
#define HEAP_VIRTUAL_SLACK (4 << 20) // headroom inside the window
#define LINEAR_HEAP_SIZE (4 << 20)

extern char *fake_heap_start;
extern char *fake_heap_end;

// libctru defines these but does not declare them in any header
extern u32 __ctru_heap;
extern u32 __ctru_linear_heap;
extern u32 __ctru_heap_size;
extern u32 __ctru_linear_heap_size;

void __system_allocateHeaps(void);

void __system_allocateHeaps(void)
{
    Handle reslimit;
    if (R_FAILED(svcGetResourceLimit(&reslimit, CUR_PROCESS_HANDLE))) {
        svcBreak(USERBREAK_PANIC);
        return;
    }
    s64 max_commit = 0, current_commit = 0;
    ResourceLimitType type = RESLIMIT_COMMIT;
    svcGetResourceLimitLimitValues(&max_commit, reslimit, &type, 1);
    svcGetResourceLimitCurrentValues(&current_commit, reslimit, &type, 1);
    svcCloseHandle(reslimit);

    u32 remaining = (u32) (max_commit - current_commit) & ~0xFFF;

    // Give the normal heap as much as it can address, and whatever is left over
    // to the linear heap so that no granted memory goes unused
    if (remaining < (16 << 20)) {
        svcBreak(USERBREAK_PANIC);
        return;
    }
    u32 heap = remaining - LINEAR_HEAP_SIZE;
    if (heap > HEAP_VIRTUAL_SIZE - HEAP_VIRTUAL_SLACK) {
        heap = HEAP_VIRTUAL_SIZE - HEAP_VIRTUAL_SLACK;
    }
    // Retry with a smaller heap if the kernel cannot satisfy the full request
    s32 rc = (s32) svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, heap,
                                    MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE);
    while (rc < 0 && heap >= (24 << 20)) {
        heap -= 8 << 20;
        rc = (s32) svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, heap,
                                    MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE);
    }
    if (rc < 0) {
        svcBreak(USERBREAK_PANIC);
        return;
    }
    u32 linear = remaining - heap;
    rc = (s32) svcControlMemory(&__ctru_linear_heap, 0, 0, linear,
                                MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE);
    if (rc < 0 && linear > LINEAR_HEAP_SIZE) {
        // The leftover did not fit in the linear region; fall back to the
        // minimum we actually need and leave the rest uncommitted
        linear = LINEAR_HEAP_SIZE;
        rc = (s32) svcControlMemory(&__ctru_linear_heap, 0, 0, linear,
                                    MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE);
    }
    if (rc < 0) {
        svcBreak(USERBREAK_PANIC);
        return;
    }

    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);

    __ctru_heap_size = heap;
    __ctru_linear_heap_size = linear;
    fake_heap_start = (char *) __ctru_heap;
    fake_heap_end = fake_heap_start + heap;
}

static void center_mouse_cursor(void)
{
    int x = screen_width() / 2;
    int y = screen_height() / 2;
    system_set_mouse_position(&x, &y);
    mouse_set_position(x, y);
}

static void log_dsp_firmware_presence(void)
{
    // SDL's n3ds audio backend calls ndspInit(), which needs either
    // sdmc:/3ds/dspfirm.cdc or an "hb:ndsp" handle handed over by the
    // homebrew launcher. Without either one, audio silently stays off, so
    // report up front which of the two we have.
    Handle file;
    FS_Path path = fsMakePath(PATH_ASCII, "/3ds/dspfirm.cdc");
    Result rc = FSUSER_OpenFileDirectly(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), path,
        FS_OPEN_READ, 0);
    if (R_SUCCEEDED(rc)) {
        FSFILE_Close(file);
        SDL_Log("Found sdmc:/3ds/dspfirm.cdc");
    } else {
        if (envGetHandle("hb:ndsp")) {
            SDL_Log("Found ndsp handle from the homebrew launcher");
        } else {
            SDL_Log("WARNING: no audio: copy dspfirm.cdc to sdmc:/3ds/dspfirm.cdc");
        }
    }
}

#ifdef N3DS_EXIT_TRACE
/*
 * libctru calls this first thing during process exit, before it unmounts the
 * SD card. If the shutdown hangs anywhere in the service teardown, this is the
 * last breadcrumb we can leave on the SD card.
 */
void userAppExit(void)
{
    n3ds_trace("userAppExit: enter");
}

/*
 * aptJumpToHomeMenu and the aptDsp* helpers live in the same libctru
 * translation unit as aptMainLoop, so the linker cannot wrap them. The hook
 * list is the supported way to observe the trip to the HOME menu, which is
 * where the shutdown sequence begins.
 */
static aptHookCookie home_menu_hook;

static void on_apt_hook(APT_HookType event, void *param)
{
    (void) param;
    switch (event) {
    case APTHOOK_ONSLEEP:
        n3ds_trace("apt hook: ON_SLEEP");
        n3ds_trace_enable_deep("asleep");
        break;
    case APTHOOK_ONWAKEUP:
        n3ds_trace("apt hook: ON_WAKEUP");
        break;
    case APTHOOK_ONSUSPEND:
        n3ds_trace("apt hook: ON_SUSPEND (jumping to home menu)");
        n3ds_trace_enable_deep("home menu");
        break;
    case APTHOOK_ONRESTORE:
        n3ds_trace("apt hook: ON_RESTORE");
        n3ds_trace_disable_deep("back in the foreground");
        break;
    case APTHOOK_ONEXIT:
        n3ds_trace("apt hook: ON_EXIT");
        n3ds_trace_enable_deep("exiting");
        break;
    default:
        break;
    }
}

/*
 * DSP sleep/wake breadcrumbs.
 *
 * A trip to the HOME menu puts the DSP to sleep, and libctru does that by
 * calling the ndsp hook callback on the APT event handler thread. That callback
 * ends in ndspFinalize(), which writes a suspend request to the DSP and then
 * spins until the DSP acknowledges it -- with no timeout. If the acknowledgement
 * never arrives, the APT event handler thread is stuck there forever, and
 * aptExit() later joins that thread with an infinite timeout.
 *
 * These records show whether a sleep was entered and, crucially, whether it
 * ever came back.
 */
static dspHookCookie dsp_trace_hook;

static void on_dsp_hook(DSP_HookType hook)
{
    switch (hook) {
    case DSPHOOK_ONSLEEP:
        n3ds_trace("dsp hook: ON_SLEEP enter");
        break;
    case DSPHOOK_ONWAKEUP:
        n3ds_trace("dsp hook: ON_WAKEUP enter");
        break;
    case DSPHOOK_ONCANCEL:
        n3ds_trace("dsp hook: ON_CANCEL enter");
        break;
    default:
        n3ds_trace("dsp hook: %d enter", (int) hook);
        break;
    }
}
#endif // N3DS_EXIT_TRACE

/*
 * libctru defines these in dsp.c but declares them nowhere; apt.c only has
 * weak stubs, so an external reference resolves to the real thing.
 *
 * aptDspCancel is the one we want. It fires DSPHOOK_ONCANCEL, which makes
 * ndsp clear bSleeping and signal its sleep event -- releasing the ndsp thread
 * from the LightEvent_Wait it is parked in -- and sets bCancelReceived, which
 * makes the ndspExit() that SDL's audio backend calls skip ndspFinalize(). That
 * function writes a suspend request to the DSP and then polls for the
 * acknowledgement forever, so it would be the next hang. aptDspWakeup would
 * release the thread too, but it reloads the DSP component (panicking if that
 * fails) and then leaves ndspFinalize() to run.
 *
 * Both are no-ops unless the DSP is actually asleep, so calling this
 * unconditionally is safe.
 */
void aptDspCancel(void);

/*
 * Console model and CPU time budget.
 *
 * apt:srvrd reports whether the title runs on New 3DS family hardware, and
 * apt:serv sets how much of each vblank the app may use. Homebrew titles get 80%
 * of a vblank by default; New 3DS family consoles can be granted 100%. The limit
 * is a percentage of the vblank, not a clock change, so raising it does nothing
 * on the Old 3DS/Old 2DS, where less than 80% is already all the CPU has.
 *
 * Detection is runtime rather than a build flag so one build covers every model.
 */
static struct {
    int checked;
    int is_new_3ds;
    int cpu_time_limit;
} n3ds_caps;

static void detect_n3ds_caps(void)
{
    n3ds_caps.checked = 1;
    n3ds_caps.is_new_3ds = 0;
    n3ds_caps.cpu_time_limit = 0;

    bool is_new = false;
    if (R_FAILED(APT_CheckNew3DS(&is_new))) {
        SDL_Log("New 3DS detection failed: assuming the original models");
        return;
    }
    n3ds_caps.is_new_3ds = is_new ? 1 : 0;

    // 100% only buys headroom on the New 3DS family, whose faster CPU can use
    // it. On the older models there is no spare capacity to grant, so leave the
    // system default in place.
    if (!is_new) {
        return;
    }
    if (R_FAILED(APT_SetAppCpuTimeLimit(100))) {
        SDL_Log("Could not raise the CPU time limit: keeping the default");
        return;
    }
    // Read the value back rather than assuming it took, so the startup log
    // reports what the kernel actually granted. Runs once, not per frame.
    u32 percent = 0;
    if (R_SUCCEEDED(APT_GetAppCpuTimeLimit(&percent))) {
        n3ds_caps.cpu_time_limit = (int) percent;
    }
}

int platform_is_new_3ds(void)
{
    if (!n3ds_caps.checked) {
        detect_n3ds_caps();
    }
    return n3ds_caps.is_new_3ds;
}

/*
 * Raise the per-frame tick cap on New 3DS family hardware, which has the CPU
 * headroom to simulate more per frame at the hyper speeds. The Old 3DS/Old 2DS
 * keeps the engine default: running past what a tick costs there makes the whole
 * frame overrun the vblank, so the game would run slower rather than faster.
 */
int platform_get_max_ticks_per_frame(void)
{
    return platform_is_new_3ds() ? MAX_TICKS_PER_FRAME * 2 : MAX_TICKS_PER_FRAME;
}

void platform_prepare_exit(void)
{
    /*
     * Closing the app from the HOME menu leaves the DSP asleep, because the app
     * is never restored to the foreground. The ndsp thread is parked waiting
     * for a wakeup that will never come, and ndspExit() -- reached from
     * teardown() through SDL's audio backend -- joins that thread with an
     * infinite timeout. Cancelling the sleep first lets the teardown finish.
     */
    n3ds_trace("platform_prepare_exit: cancelling DSP sleep (component loaded: %d)",
        (int) dspIsComponentLoaded());
    aptDspCancel();
    n3ds_trace("platform_prepare_exit: done");
}

void platform_init_callback(void)
{
#ifdef N3DS_EXIT_TRACE
    aptHook(&home_menu_hook, on_apt_hook, NULL);
    dspHook(&dsp_trace_hook, on_dsp_hook);
    n3ds_trace_start_watchdog();
#endif
    touch_set_mode(TOUCH_MODE_TOUCHPAD);
    center_mouse_cursor();
    // Log the memory we were granted: image_init() needs ~50 MiB of heap, so
    // these numbers identify an out-of-memory failure without a debugger
    SDL_Log("Memory: application region %d KiB, heap %d KiB, linear heap %d KiB",
        (int) (osGetMemRegionSize(MEMREGION_APPLICATION) / 1024),
        (int) (envGetHeapSize() / 1024), (int) (envGetLinearHeapSize() / 1024));
    if (!n3ds_caps.checked) {
        detect_n3ds_caps();
    }
    SDL_Log("Console: %s, CPU time limit %d%%", n3ds_caps.is_new_3ds ? "New 3DS family" : "original 3DS",
        n3ds_caps.cpu_time_limit);
    log_dsp_firmware_presence();
}
