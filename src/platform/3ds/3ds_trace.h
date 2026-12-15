#ifndef PLATFORM_3DS_TRACE_H
#define PLATFORM_3DS_TRACE_H

#if defined(__3DS__) && defined(N3DS_EXIT_TRACE)

/*
 * Diagnostics for the shutdown problem: closing the app from the HOME menu
 * used to leave it running forever, so we need a record of exactly which call
 * in the teardown chain never returns.
 *
 * Everything is written to sdmc:/3ds/julius/exit-trace.txt with a timestamp
 * and thread id, flushed per line, because the process may never get a chance
 * to close the file. A separate file is used so that the trace stays usable
 * even after the normal julius-log.txt has been closed.
 */
void n3ds_trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/*
 * Also trace every blocking primitive on the shutdown path (thread joins,
 * condition variables, events). Off by default because the audio thread waits
 * on a condition variable about twenty times per second.
 */
void n3ds_trace_enable_deep(const char *reason);

/*
 * Turns the per-primitive tracing off again, e.g. when the app comes back to
 * the foreground after a trip to the HOME menu.
 */
void n3ds_trace_disable_deep(const char *reason);

/*
 * Arms the close watchdog: a thread that reports who is blocked on what every
 * two seconds once a close has been ordered, and terminates the process if the
 * teardown has not finished after ~16 s. Call once during startup.
 */
void n3ds_trace_start_watchdog(void);

/*
 * Closes the trace file while the SD card is still mounted. Must be the last
 * trace call: writing after libctru unmounts the filesystem dereferences a
 * freed FATFS handle and crashes.
 */
void n3ds_trace_close(void);

#else

#define n3ds_trace(...) ((void) 0)
#define n3ds_trace_enable_deep(reason) ((void) 0)
#define n3ds_trace_disable_deep(reason) ((void) 0)
#define n3ds_trace_start_watchdog() ((void) 0)
#define n3ds_trace_close() ((void) 0)

#endif // __3DS__ && N3DS_EXIT_TRACE
#endif // PLATFORM_3DS_TRACE_H
