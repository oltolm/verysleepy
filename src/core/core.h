// What the parts of the core share: errors, the log, progress and the settings.
#pragma once

#include "base.h"

// Sets the message sleepy_last_error returns and yields code: return core_fail(SLEEPY_ERR_FAILED, "...").
// The code is yielded here, not by core_fail_, so the compiler sees what a failure returns.
#define core_fail(code, fmt, ...) \
    ({ PRINTF_CHECK(fmt __VA_OPT__(,) __VA_ARGS__); core_fail_(L"" fmt __VA_OPT__(,) __VA_ARGS__); (SleepyErr)(code); })
void core_fail_(const wchar_t *fmt, ...);
// The same with ": <system message> (error n)" for GetLastError() appended; yields SLEEPY_ERR_FAILED.
#define core_fail_win32(what) (core_fail_win32_(what), SLEEPY_ERR_FAILED)
void core_fail_win32_(Str what);

#define core_fail_memory() core_fail(SLEEPY_ERR_FAILED, "Not enough memory")
#define core_fail_cancelled() core_fail(SLEEPY_ERR_CANCELLED, "Cancelled by the user.")

// To the sleepy_set_log function; without one, to stderr. level: SLEEPY_LOG_*.
#define core_logf(level, fmt, ...) \
    do { PRINTF_CHECK(fmt __VA_OPT__(,) __VA_ARGS__); core_logf_((level), L"" fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
void core_logf_(int level, const wchar_t *fmt, ...);
bool core_log_has_sink(void);

// A caller's progress callback; fn may be NULL.
typedef struct Progress {
    SleepyProgressFn fn;
    void *ctx;
} Progress;

// false: the user cancelled.
static inline bool progress_report(Progress p, Str message, int done, int total)
{
    return !p.fn || p.fn(p.ctx, message, done, total);
}

// For the session: the capture deletes its file when it closes (capture.c).
void capture_own_file(SleepyCapture *capture);

// Appends the symbol search path from the settings, and the symbol server's cache (download:
// and the server); symbols.c.
void symbols_path(Buf *b, bool download);

// A string argument from the API: SLEEPY_ERR_INVALID when it is malformed.
static inline SleepyErr check_str(SleepyStr s)
{
    if (s.len < 0 || (s.len > 0 && !s.chars))
        return core_fail(SLEEPY_ERR_INVALID, "Invalid string argument");
    return SLEEPY_OK;
}
