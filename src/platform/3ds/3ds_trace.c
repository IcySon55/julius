/*
 * Shutdown tracing for the 3DS port.
 *
 * Closing the app from the HOME menu leaves the process running forever, and
 * the normal log stops at "Exiting game". To find out which call in the
 * teardown chain never returns, every function on that chain is intercepted
 * with the linker's --wrap feature (see CMakeLists.txt) and bracketed with an
 * entry/exit record. If a record appears without its matching exit, that call
 * is where we hang.
 *
 * The blocking primitives (thread joins, condition variables, events) also
 * record their caller, so the exact call site can be resolved with
 * arm-none-eabi-addr2line against julius.elf.
 *
 * Everything goes to sdmc:/3ds/julius/exit-trace.txt, flushed per line, so
 * the tail survives even when the process is killed.
 */
#include "3ds_trace.h"

#if defined(__3DS__) && defined(N3DS_EXIT_TRACE)

#include <3ds.h>
#include <3ds/romfs.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// libctru defines this but does not declare it in any header
void __syscall_exit(int rc);

#define SDL_MAIN_HANDLED
#include "SDL.h"

#define TRACE_PATH "sdmc:/3ds/julius/exit-trace.txt"
#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000)
// Deep tracing covers the audio and GSP event loops, which would otherwise
// write thousands of lines per second. Stop once we have enough.
#define DEEP_TRACE_LINE_LIMIT 50000
// Big enough for a full deep-traced session plus the one before it
#define TRACE_MAX_SIZE (8 * 1024 * 1024)

// LightLock's unlocked state is 1, so this is a valid static initializer
static LightLock trace_lock = 1;
// A raw file descriptor rather than a FILE*: libc's exit() calls
// __stdio_exit_handler, which closes every stdio stream. With a FILE* the
// trace therefore goes silent exactly at the point we care about.
static int trace_fd = -1;
static volatile bool trace_closed;
static u64 trace_base;
static char trace_line[512];
static volatile bool deep_trace;
static volatile int deep_lines;

static const char *apt_command_name(APT_Command cmd)
{
    switch (cmd) {
    case APTCMD_NONE:               return "NONE";
    case APTCMD_WAKEUP:             return "WAKEUP";
    case APTCMD_REQUEST:            return "REQUEST";
    case APTCMD_RESPONSE:           return "RESPONSE";
    case APTCMD_EXIT:               return "EXIT";
    case APTCMD_MESSAGE:            return "MESSAGE";
    case APTCMD_HOMEBUTTON_ONCE:    return "HOMEBUTTON_ONCE";
    case APTCMD_HOMEBUTTON_TWICE:   return "HOMEBUTTON_TWICE";
    case APTCMD_DSP_SLEEP:          return "DSP_SLEEP";
    case APTCMD_DSP_WAKEUP:         return "DSP_WAKEUP";
    case APTCMD_WAKEUP_EXIT:        return "WAKEUP_EXIT";
    case APTCMD_WAKEUP_PAUSE:       return "WAKEUP_PAUSE";
    case APTCMD_WAKEUP_CANCEL:      return "WAKEUP_CANCEL";
    case APTCMD_WAKEUP_CANCELALL:   return "WAKEUP_CANCELALL";
    case APTCMD_WAKEUP_POWERBUTTON: return "WAKEUP_POWERBUTTON";
    case APTCMD_WAKEUP_JUMPTOHOME:  return "WAKEUP_JUMPTOHOME";
    case APTCMD_SYSAPPLET_REQUEST:  return "SYSAPPLET_REQUEST";
    case APTCMD_WAKEUP_LAUNCHAPP:   return "WAKEUP_LAUNCHAPP";
    default:                        return "?";
    }
}

static void trace_write(const char *text, int len)
{
    if (trace_fd < 0 || len <= 0) {
        return;
    }
    int written = 0;
    while (written < len) {
        int rc = write(trace_fd, text + written, len - written);
        if (rc <= 0) {
            break;
        }
        written += rc;
    }
}

static void trace_open(void)
{
    if (trace_fd >= 0 || trace_closed) {
        return;
    }
    // Rotate rather than grow without bound: the SD card also holds the game
    struct stat st;
    if (stat(TRACE_PATH, &st) == 0 && st.st_size > TRACE_MAX_SIZE) {
        char backup[128];
        snprintf(backup, sizeof backup, "%s.1", TRACE_PATH);
        remove(backup);
        rename(TRACE_PATH, backup);
    }
    // Append, so that several runs can be compared; each one gets a header
    trace_fd = open(TRACE_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (trace_fd < 0) {
        return;
    }
    trace_base = svcGetSystemTick();
    int len = snprintf(trace_line, sizeof trace_line,
        "\n=== session start: heap %d KiB, linear %d KiB, region %d KiB ===\n",
        (int) (envGetHeapSize() / 1024), (int) (envGetLinearHeapSize() / 1024),
        (int) (osGetMemRegionSize(MEMREGION_APPLICATION) / 1024));
    if (len < 0 || len >= (int) sizeof trace_line) {
        len = (int) strlen(trace_line);
    }
    trace_write(trace_line, len);
}

// The watchdog must never be blocked by the thread it is watching, so it takes
// the lock with a try and drops the record if it is busy
static void trace_record(bool blocking, const char *fmt, va_list ap);

void n3ds_trace(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    trace_record(true, fmt, ap);
    va_end(ap);
}

static void trace_record(bool blocking, const char *fmt, va_list ap)
{
    if (blocking) {
        LightLock_Lock(&trace_lock);
    } else if (LightLock_TryLock(&trace_lock) != 0) {
        return;
    }
    trace_open();
    if (trace_fd >= 0) {
        u64 ms = (svcGetSystemTick() - trace_base) / TICKS_PER_MS;
        u32 tid = 0;
        svcGetThreadId(&tid, CUR_THREAD_HANDLE);
        int len = snprintf(trace_line, sizeof trace_line, "[%5lu.%03lu][%08X] ",
            (unsigned long) (ms / 1000), (unsigned long) (ms % 1000), (unsigned int) tid);
        if (len < 0 || len >= (int) sizeof trace_line) {
            len = (int) strlen(trace_line);
        }
        va_list ap2;
        va_copy(ap2, ap);
        int n = vsnprintf(trace_line + len, sizeof trace_line - len, fmt, ap2);
        va_end(ap2);
        if (n < 0) {
            n = 0;
        } else if (n >= (int) (sizeof trace_line - len)) {
            n = (int) sizeof trace_line - len - 1;
        }
        len += n;
        if (len < (int) sizeof trace_line - 1) {
            trace_line[len++] = '\n';
        }
        trace_write(trace_line, len);
    }
    LightLock_Unlock(&trace_lock);
}

/*
 * Close watchdog.
 *
 * Closing the app from the HOME menu leaves the process alive forever, so a
 * single trace of the call chain is not enough: we need to know that the
 * process is still stuck in the same place minutes later. This thread wakes up
 * on a timer and, once a close has been ordered, re-dumps who is blocked on
 * what. Repeated identical dumps with a growing age prove a deadlock, and the
 * heartbeat also shows that the trace itself is still working.
 *
 * If the main thread stays blocked in the same wait for CLOSE_GRACE_MS, the
 * watchdog terminates the process itself. Whatever the deadlock turns out to
 * be, the user should never be left with an app that cannot be closed. Only a
 * provably stuck main thread triggers that: while teardown keeps making
 * progress (no pending wait, or a fresh one) the watchdog never interferes,
 * so a slow but healthy save cannot be cut short.
 *
 * The thread runs for the whole lifetime of the process and stays quiet until
 * a close is ordered: tearing it down again would need to be race free against
 * its own file I/O, and that is not worth the complexity in diagnostics code.
 */
#define CLOSE_TICK_MS 1000
// A main thread parked in one tracked wait for this long is deadlocked.
#define CLOSE_GRACE_TICKS 5
// Absolute backstop. A hang in code we do not track (ndspFinalize polls the DSP
// with no timeout, for instance) never registers a wait, so the rule above can
// not see it. No legitimate teardown takes this long.
#define CLOSE_HARD_TICKS 30
static volatile bool watchdog_started;
static Thread watchdog_thread;
static Handle watchdog_timer;
static volatile int watchdog_ticks;
static volatile int watchdog_close_ticks;
static u32 watchdog_main_tid;

static void dump_other_waiters_to(u32 own_tid, bool blocking);
static unsigned long main_thread_wait_age(bool *same_out);

// Never waits for the trace lock: the watchdog has to keep reporting even when
// the thread it is watching is holding it inside a call that never returns
static void watchdog_trace(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    trace_record(false, fmt, ap);
    va_end(ap);
}

static void watchdog_main(void *arg)
{
    (void) arg;
    const s64 timeout = TICKS_PER_MS * CLOSE_TICK_MS;
    while (true) {
        if (svcSetTimer(watchdog_timer, timeout, 0) != 0) {
            break;
        }
        svcWaitSynchronization(watchdog_timer, timeout + TICKS_PER_MS * 500);
        svcClearTimer(watchdog_timer);
        if (!aptShouldClose()) {
            continue;
        }
        bool same_wait;
        unsigned long age = main_thread_wait_age(&same_wait);
        watchdog_trace("--- watchdog %d: active=%d home=%d gpu=%d dsp=%d, main wait %lu ms%s ---",
            ++watchdog_ticks, aptIsActive() ? 1 : 0,
            aptShouldJumpToHome() ? 1 : 0, gspHasGpuRight() ? 1 : 0,
            dspIsComponentLoaded() ? 1 : 0, age, same_wait ? " (unchanged)" : "");
        dump_other_waiters_to(0, false);
        if (same_wait && age >= CLOSE_GRACE_TICKS * CLOSE_TICK_MS) {
            watchdog_trace("watchdog: main thread stuck in the same wait for %lu ms, forcing exit", age);
            svcExitProcess();
        }
        if (++watchdog_close_ticks >= CLOSE_HARD_TICKS) {
            watchdog_trace("watchdog: close still unfinished after %d ticks, forcing exit",
                watchdog_close_ticks);
            svcExitProcess();
        }
    }
}

void n3ds_trace_start_watchdog(void)
{
    if (watchdog_started) {
        return;
    }
    if (svcCreateTimer(&watchdog_timer, RESET_ONESHOT) != 0) {
        return;
    }
    // Called from the thread that owns the teardown sequence
    svcGetThreadId(&watchdog_main_tid, CUR_THREAD_HANDLE);
    watchdog_started = true;
    watchdog_thread = threadCreate(watchdog_main, NULL, 0x4000, 0x3F, -1, true);
    if (!watchdog_thread) {
        watchdog_started = false;
        svcCloseHandle(watchdog_timer);
        return;
    }
    n3ds_trace("close watchdog armed");
}

void n3ds_trace_close(void)
{
    // The SD filesystem is torn down during the exit sequence, after which the
    // devoptab entry for our fd is cleared and any further write() dereferences
    // a null device. Close the file while the card is still mounted; every
    // later trace call then becomes a no-op.
    LightLock_Lock(&trace_lock);
    trace_closed = true;
    if (trace_fd >= 0) {
        close(trace_fd);
        trace_fd = -1;
    }
    LightLock_Unlock(&trace_lock);
}

void n3ds_trace_enable_deep(const char *reason)
{
    if (deep_trace) {
        return;
    }
    deep_trace = true;
    n3ds_trace("deep tracing enabled (%s)", reason);
}

void n3ds_trace_disable_deep(const char *reason)
{
    if (!deep_trace) {
        return;
    }
    deep_trace = false;
    n3ds_trace("deep tracing disabled (%s)", reason);
}

static bool deep_allowed(void)
{
    if (!deep_trace) {
        return false;
    }
    return ++deep_lines <= DEEP_TRACE_LINE_LIMIT;
}

static void trace_leave(const char *what, u64 start);

/*
 * Threads that are blocked right now.
 *
 * The audio thread usually starts waiting long before we enable deep tracing,
 * so it would never get round to logging its own entry. Instead every blocking
 * call registers itself here (no file I/O), and whenever any thread enters a
 * blocking call we dump the others. If the dumped thread never wakes up, that
 * is the one we are waiting for.
 */
#define MAX_PENDING_WAITS 16
struct pending_wait {
    volatile bool active;
    u32 tid;
    const void *object;
    const char *what;
    u64 start;
};
static struct pending_wait pending_waits[MAX_PENDING_WAITS];
static LightLock wait_lock = 1;

static void register_wait(const void *object, const char *what, u64 *slot_out)
{
    u32 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    u64 start = svcGetSystemTick();
    LightLock_Lock(&wait_lock);
    for (int i = 0; i < MAX_PENDING_WAITS; i++) {
        if (!pending_waits[i].active) {
            pending_waits[i].object = object;
            pending_waits[i].what = what;
            pending_waits[i].tid = tid;
            pending_waits[i].start = start;
            pending_waits[i].active = true;
            break;
        }
    }
    LightLock_Unlock(&wait_lock);
    *slot_out = start;
}

static void unregister_wait(void)
{
    u32 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    LightLock_Lock(&wait_lock);
    for (int i = MAX_PENDING_WAITS - 1; i >= 0; i--) {
        if (pending_waits[i].active && pending_waits[i].tid == tid) {
            pending_waits[i].active = false;
            break;
        }
    }
    LightLock_Unlock(&wait_lock);
}

static void dump_other_waiters(u32 own_tid)
{
    dump_other_waiters_to(own_tid, true);
}

static void dump_other_waiters_to(u32 own_tid, bool blocking)
{
    struct pending_wait snapshot[MAX_PENDING_WAITS];
    int count = 0;
    if (blocking) {
        LightLock_Lock(&wait_lock);
    } else if (LightLock_TryLock(&wait_lock) != 0) {
        return;
    }
    for (int i = 0; i < MAX_PENDING_WAITS; i++) {
        if (pending_waits[i].active && pending_waits[i].tid != own_tid) {
            snapshot[count++] = pending_waits[i];
        }
    }
    LightLock_Unlock(&wait_lock);
    for (int i = 0; i < count; i++) {
        unsigned long ms = (unsigned long)
            ((svcGetSystemTick() - snapshot[i].start) / TICKS_PER_MS);
        if (blocking) {
            n3ds_trace("    blocked: tid %08X in %s(%p) for %lu ms",
                (unsigned int) snapshot[i].tid, snapshot[i].what, snapshot[i].object, ms);
        } else {
            watchdog_trace("    blocked: tid %08X in %s(%p) for %lu ms",
                (unsigned int) snapshot[i].tid, snapshot[i].what, snapshot[i].object, ms);
        }
    }
}

// Registers the caller and, while deep tracing is on, dumps the other blocked
// threads. Returns the start tick; pass it to trace_leave_blocking().
// Registration always happens (it is cheap and lock-free I/O wise) so that a
// thread which started waiting before deep tracing was armed still shows up.
static u64 trace_blocking(const char *what, const void *object, bool verbose)
{
    u64 start;
    register_wait(object, what, &start);
    if (verbose) {
        u32 tid = 0;
        svcGetThreadId(&tid, CUR_THREAD_HANDLE);
        dump_other_waiters(tid);
    }
    return start;
}

static void trace_leave_blocking(const char *what, u64 start)
{
    unregister_wait();
    trace_leave(what, start);
}

// Age in ms of the wait the main thread is currently inside, or 0 when it is
// not inside a tracked blocking call. *same_out reports whether it is still the
// wait the watchdog saw on the previous tick, which is what distinguishes a
// deadlock from teardown merely taking its time.
static unsigned long main_thread_wait_age(bool *same_out)
{
    static u64 seen_start;
    struct pending_wait found;
    bool have = false;
    *same_out = false;
    if (LightLock_TryLock(&wait_lock) != 0) {
        return 0;
    }
    for (int i = 0; i < MAX_PENDING_WAITS; i++) {
        if (pending_waits[i].active && pending_waits[i].tid == watchdog_main_tid) {
            found = pending_waits[i];
            have = true;
            break;
        }
    }
    LightLock_Unlock(&wait_lock);
    if (!have) {
        seen_start = 0;
        return 0;
    }
    *same_out = found.start == seen_start && seen_start != 0;
    seen_start = found.start;
    return (unsigned long) ((svcGetSystemTick() - found.start) / TICKS_PER_MS);
}

static u64 trace_enter(const char *what)
{
    n3ds_trace("%s: enter", what);
    return svcGetSystemTick();
}

static void trace_leave(const char *what, u64 start)
{
    unsigned long ms = (unsigned long) ((svcGetSystemTick() - start) / TICKS_PER_MS);
    n3ds_trace("%s: exit after %lu ms", what, ms);
}

/* ------------------------------------------------------------------ *
 * Julius teardown chain
 * ------------------------------------------------------------------ */

// The __wrap_ functions below have no declarations anywhere; that is expected
#pragma GCC diagnostic ignored "-Wmissing-prototypes"

extern void __real_game_exit(void);
void __wrap_game_exit(void)
{
    u64 start = trace_enter("game_exit");
    __real_game_exit();
    trace_leave("game_exit", start);
}

extern void __real_video_shutdown(void);
void __wrap_video_shutdown(void)
{
    u64 start = trace_enter("  video_shutdown");
    __real_video_shutdown();
    trace_leave("  video_shutdown", start);
}

extern void __real_settings_save(void);
void __wrap_settings_save(void)
{
    u64 start = trace_enter("  settings_save");
    __real_settings_save();
    trace_leave("  settings_save", start);
}

extern void __real_config_save(void);
void __wrap_config_save(void)
{
    u64 start = trace_enter("  config_save");
    __real_config_save();
    trace_leave("  config_save", start);
}

extern void __real_sound_system_shutdown(void);
void __wrap_sound_system_shutdown(void)
{
    u64 start = trace_enter("  sound_system_shutdown");
    __real_sound_system_shutdown();
    trace_leave("  sound_system_shutdown", start);
}

extern void __real_sound_device_close(void);
void __wrap_sound_device_close(void)
{
    u64 start = trace_enter("    sound_device_close");
    __real_sound_device_close();
    trace_leave("    sound_device_close", start);
}

extern void __real_Mix_CloseAudio(void);
void __wrap_Mix_CloseAudio(void)
{
    u64 start = trace_enter("      Mix_CloseAudio");
    __real_Mix_CloseAudio();
    trace_leave("      Mix_CloseAudio", start);
}

extern void __real_platform_screen_destroy(void);
void __wrap_platform_screen_destroy(void)
{
    u64 start = trace_enter("platform_screen_destroy");
    __real_platform_screen_destroy();
    trace_leave("platform_screen_destroy", start);
}

extern void __real_SDL_DestroyTexture(SDL_Texture *texture);
void __wrap_SDL_DestroyTexture(SDL_Texture *texture)
{
    trace_enter("  SDL_DestroyTexture");
    __real_SDL_DestroyTexture(texture);
}

extern void __real_SDL_DestroyRenderer(SDL_Renderer *renderer);
void __wrap_SDL_DestroyRenderer(SDL_Renderer *renderer)
{
    trace_enter("  SDL_DestroyRenderer");
    __real_SDL_DestroyRenderer(renderer);
}

extern void __real_SDL_DestroyWindow(SDL_Window *window);
void __wrap_SDL_DestroyWindow(SDL_Window *window)
{
    trace_enter("  SDL_DestroyWindow");
    __real_SDL_DestroyWindow(window);
}

extern void __real_SDL_Quit(void);
void __wrap_SDL_Quit(void)
{
    u64 start = trace_enter("SDL_Quit");
    __real_SDL_Quit();
    trace_leave("SDL_Quit", start);
}

extern void __real_SDL_QuitSubSystem(Uint32 flags);
void __wrap_SDL_QuitSubSystem(Uint32 flags)
{
    n3ds_trace("  SDL_QuitSubSystem: enter flags=%08X", (unsigned int) flags);
    __real_SDL_QuitSubSystem(flags);
}

extern void __real_SDL_AudioQuit(void);
void __wrap_SDL_AudioQuit(void)
{
    u64 start = trace_enter("  SDL_AudioQuit");
    __real_SDL_AudioQuit();
    trace_leave("  SDL_AudioQuit", start);
}

extern void __real_SDL_VideoQuit(void);
void __wrap_SDL_VideoQuit(void)
{
    u64 start = trace_enter("  SDL_VideoQuit");
    __real_SDL_VideoQuit();
    trace_leave("  SDL_VideoQuit", start);
}

extern void __real_SDL_TouchQuit(void);
void __wrap_SDL_TouchQuit(void)
{
    trace_enter("    SDL_TouchQuit");
    __real_SDL_TouchQuit();
}

extern void __real_SDL_MouseQuit(void);
void __wrap_SDL_MouseQuit(void)
{
    trace_enter("    SDL_MouseQuit");
    __real_SDL_MouseQuit();
}

extern void __real_SDL_KeyboardQuit(void);
void __wrap_SDL_KeyboardQuit(void)
{
    trace_enter("    SDL_KeyboardQuit");
    __real_SDL_KeyboardQuit();
}

extern void __real_SDL_JoystickQuit(void);
void __wrap_SDL_JoystickQuit(void)
{
    u64 start = trace_enter("    SDL_JoystickQuit");
    __real_SDL_JoystickQuit();
    trace_leave("    SDL_JoystickQuit", start);
}

extern int __real_SDL_WaitThread(SDL_Thread *thread, int *status);
int __wrap_SDL_WaitThread(SDL_Thread *thread, int *status)
{
    n3ds_trace("      SDL_WaitThread: enter thread=%p caller=%p", (void *) thread,
        __builtin_return_address(0));
    u64 start = trace_blocking("SDL_WaitThread", thread, true);
    int rc = __real_SDL_WaitThread(thread, status);
    trace_leave_blocking("      SDL_WaitThread", start);
    return rc;
}

/* ------------------------------------------------------------------ *
 * libctru service shutdown
 * ------------------------------------------------------------------ */

extern void __real_ndspInit(void);
void __wrap_ndspInit(void)
{
    u64 start = trace_enter("ndspInit");
    __real_ndspInit();
    trace_leave("ndspInit", start);
}

extern void __real_ndspExit(void);
void __wrap_ndspExit(void)
{
    n3ds_trace("      ndspExit: enter (dsp component loaded: %d)", (int) dspIsComponentLoaded());
    u64 start = svcGetSystemTick();
    __real_ndspExit();
    trace_leave("      ndspExit", start);
}

// aptJumpToHomeMenu and the DSP sleep/cancel path are called from inside
// libctru's own apt.c, so --wrap cannot intercept them; the apt and dsp hooks
// registered in 3ds.c observe those transitions instead.

extern void __real_gfxExit(void);
void __wrap_gfxExit(void)
{
    n3ds_trace("    gfxExit: enter (gpu right: %d)", (int) gspHasGpuRight());
    u64 start = svcGetSystemTick();
    __real_gfxExit();
    trace_leave("    gfxExit", start);
}

extern void __real_gspExit(void);
void __wrap_gspExit(void)
{
    u64 start = trace_enter("    gspExit");
    __real_gspExit();
    trace_leave("    gspExit", start);
}

extern void __real_hidExit(void);
void __wrap_hidExit(void)
{
    u64 start = trace_enter("  hidExit");
    __real_hidExit();
    trace_leave("  hidExit", start);
}

extern void __real_irrstExit(void);
void __wrap_irrstExit(void)
{
    u64 start = trace_enter("    irrstExit");
    __real_irrstExit();
    trace_leave("    irrstExit", start);
}

extern void __real_fsExit(void);
void __wrap_fsExit(void)
{
    // Nothing after this point can reach the SD card, so this is the last
    // record we will ever see if the hang is further down
    trace_enter("fsExit");
    __real_fsExit();
}

extern void __real_srvExit(void);
void __wrap_srvExit(void)
{
    trace_enter("srvExit");
    __real_srvExit();
}

extern Result __real_archiveUnmountAll(void);
Result __wrap_archiveUnmountAll(void)
{
    trace_enter("archiveUnmountAll");
    Result rc = __real_archiveUnmountAll();
    n3ds_trace("archiveUnmountAll: returned %08lX", (unsigned long) rc);
    return rc;
}

extern void __real_aptExit(void);
void __wrap_aptExit(void)
{
    trace_enter("aptExit");
    __real_aptExit();
}

/*
 * What runs between main() returning and __appExit. main returns into libc's
 * exit(), which runs the atexit list and then reaches libctru's __syscall_exit,
 * which is what calls __ctru_exit. SDL's own main wrapper also unmounts the
 * romfs image on the way out.
 */

extern Result __real_romfsUnmount(const char *prefix);
Result __wrap_romfsUnmount(const char *prefix)
{
    u64 start = trace_enter("romfsUnmount");
    Result rc = __real_romfsUnmount(prefix);
    n3ds_trace("romfsUnmount: returned %08lX", (unsigned long) rc);
    (void) start;
    return rc;
}

// main() returns into libc's exit(), so this is the first thing that runs
// after the "main: returning" record
extern void __real_exit(int code);
void __wrap_exit(int code)
{
    trace_enter("exit");
    __real_exit(code);
}

extern void __real__exit(int code);
void __wrap__exit(int code)
{
    trace_enter("_exit");
    __real__exit(code);
}

extern int __real___call_exitprocs(int code, void *dso);
int __wrap___call_exitprocs(int code, void *dso)
{
    u64 start = trace_enter("  __call_exitprocs");
    int rc = __real___call_exitprocs(code, dso);
    trace_leave("  __call_exitprocs", start);
    return rc;
}

extern void __real___libc_fini_array(void);
void __wrap___libc_fini_array(void)
{
    trace_enter("  __libc_fini_array");
    __real___libc_fini_array();
}

extern void __real___syscall_exit(int rc);
void __wrap___syscall_exit(int rc)
{
    trace_enter("__syscall_exit");
    __real___syscall_exit(rc);
}

extern void __real___appExit(void);
void __wrap___appExit(void)
{
    u64 start = trace_enter("__appExit");
    __real___appExit();
    trace_leave("__appExit", start);
}

extern void __real___libctru_exit(int rc);
void __wrap___libctru_exit(int rc)
{
    n3ds_trace("__libctru_exit: enter rc=%d (no further records after this)", rc);
    __real___libctru_exit(rc);
    svcExitProcess();
}

/* ------------------------------------------------------------------ *
 * Blocking primitives
 * ------------------------------------------------------------------ */

extern Result __real_threadJoin(Thread thread, u64 timeout_ns);
Result __wrap_threadJoin(Thread thread, u64 timeout_ns)
{
    bool trace = deep_allowed();
    u64 start = trace_blocking("threadJoin", thread, trace);
    if (trace) {
        n3ds_trace("threadJoin: enter thread=%p timeout=%s caller=%p", (void *) thread,
            timeout_ns == U64_MAX ? "infinite" : "finite", __builtin_return_address(0));
    }
    Result rc = __real_threadJoin(thread, timeout_ns);
    if (trace) {
        trace_leave_blocking("threadJoin", start);
    } else {
        unregister_wait();
    }
    return rc;
}

extern void __real_gspWaitForEvent(GSPGPU_Event id, bool nextEvent);
void __wrap_gspWaitForEvent(GSPGPU_Event id, bool nextEvent)
{
    // gspWaitForVBlank is called once per rendered frame, so only record it
    // once the app is shutting down
    bool trace = deep_allowed();
    u64 start = trace_blocking("gspWaitForEvent", (const void *) (uintptr_t) id, trace);
    if (trace) {
        n3ds_trace("gspWaitForEvent: enter id=%d caller=%p", (int) id,
            __builtin_return_address(0));
    }
    __real_gspWaitForEvent(id, nextEvent);
    if (trace) {
        trace_leave_blocking("gspWaitForEvent", start);
    } else {
        unregister_wait();
    }
}

extern bool __real_aptMainLoop(void);
bool __wrap_aptMainLoop(void)
{
    bool running = __real_aptMainLoop();
    if (!running) {
        n3ds_trace("aptMainLoop: returned false, app is being closed");
        n3ds_trace_enable_deep("apt close requested");
    }
    return running;
}

extern Result __real_APT_ReceiveParameter(NS_APPID appID, void *buffer, size_t bufferSize,
    NS_APPID *sender, APT_Command *command, size_t *actualSize, Handle *parameter);
Result __wrap_APT_ReceiveParameter(NS_APPID appID, void *buffer, size_t bufferSize,
    NS_APPID *sender, APT_Command *command, size_t *actualSize, Handle *parameter)
{
    Result rc = __real_APT_ReceiveParameter(appID, buffer, bufferSize, sender, command,
        actualSize, parameter);
    if (R_SUCCEEDED(rc)) {
        n3ds_trace("APT_ReceiveParameter: %s (%d)", apt_command_name(*command), (int) *command);
    } else {
        n3ds_trace("APT_ReceiveParameter: failed %08lX", (unsigned long) rc);
    }
    return rc;
}

extern void __real_CondVar_Wait(CondVar *cv, LightLock *lock);
void __wrap_CondVar_Wait(CondVar *cv, LightLock *lock)
{
    bool trace = deep_allowed();
    u64 start = trace_blocking("CondVar_Wait", cv, trace);
    if (trace) {
        n3ds_trace("CondVar_Wait: enter cv=%p caller=%p", (void *) cv,
            __builtin_return_address(0));
    }
    __real_CondVar_Wait(cv, lock);
    if (trace) {
        trace_leave_blocking("CondVar_Wait", start);
    } else {
        unregister_wait();
    }
}

extern void __real_LightEvent_Wait(LightEvent *event);
void __wrap_LightEvent_Wait(LightEvent *event)
{
    bool trace = deep_allowed();
    u64 start = trace_blocking("LightEvent_Wait", event, trace);
    if (trace) {
        n3ds_trace("LightEvent_Wait: enter event=%p caller=%p", (void *) event,
            __builtin_return_address(0));
    }
    __real_LightEvent_Wait(event);
    if (trace) {
        trace_leave_blocking("LightEvent_Wait", start);
    } else {
        unregister_wait();
    }
}

/* DSP traffic tells us whether ndspFinalize's acknowledgement loop is spinning */

extern Result __real_DSP_RecvDataIsReady(u16 regNo, bool *is_ready);
Result __wrap_DSP_RecvDataIsReady(u16 regNo, bool *is_ready)
{
    if (!deep_allowed()) {
        return __real_DSP_RecvDataIsReady(regNo, is_ready);
    }
    bool ready = false;
    Result rc = __real_DSP_RecvDataIsReady(regNo, &ready);
    if (is_ready) {
        *is_ready = ready;
    }
    n3ds_trace("DSP_RecvDataIsReady: reg=%d ready=%d rc=%08lX", (int) regNo, ready ? 1 : 0, (unsigned long) rc);
    return rc;
}

extern Result __real_DSP_WriteProcessPipe(u32 channel, const void *buffer, u32 length);
Result __wrap_DSP_WriteProcessPipe(u32 channel, const void *buffer, u32 length)
{
    if (!deep_allowed()) {
        return __real_DSP_WriteProcessPipe(channel, buffer, length);
    }
    Result rc = __real_DSP_WriteProcessPipe(channel, buffer, length);
    n3ds_trace("DSP_WriteProcessPipe: channel=%d len=%d rc=%08lX", (int) channel,
        (int) length, (unsigned long) rc);
    return rc;
}

extern Result __real_DSP_RegisterInterruptEvents(Handle handle, u32 interrupt, u32 channel);
Result __wrap_DSP_RegisterInterruptEvents(Handle handle, u32 interrupt, u32 channel)
{
    Result rc = __real_DSP_RegisterInterruptEvents(handle, interrupt, channel);
    n3ds_trace("DSP_RegisterInterruptEvents: handle=%d interrupt=%d channel=%d rc=%08lX",
        (int) handle, (int) interrupt, (int) channel, (unsigned long) rc);
    return rc;
}

extern Result __real_GSPGPU_AcquireRight(u8 flags);
Result __wrap_GSPGPU_AcquireRight(u8 flags)
{
    Result rc = __real_GSPGPU_AcquireRight(flags);
    n3ds_trace("GSPGPU_AcquireRight: flags=%d rc=%08lX", (int) flags, (unsigned long) rc);
    return rc;
}

extern Result __real_GSPGPU_ReleaseRight(void);
Result __wrap_GSPGPU_ReleaseRight(void)
{
    Result rc = __real_GSPGPU_ReleaseRight();
    n3ds_trace("GSPGPU_ReleaseRight: rc=%08lX", (unsigned long) rc);
    return rc;
}

#endif // __3DS__
