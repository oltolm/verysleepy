// The last error, per thread; the log; the settings and sleepy_init.
#include <windows.h>
#include "core.h"
#include "symbols.h"

static thread_local wchar_t error_mem[2048];
static thread_local Buf error;

static Buf *error_buf(void)
{
    if (!error.cap)
        error = (Buf){ 0, false, COUNTOF(error_mem), error_mem };
    return &error;
}

SleepyStr sleepy_last_error(void)
{
    return buf_str(error_buf());
}

SleepyErr core_fail_(SleepyErr code, const wchar_t *fmt, ...)
{
    Buf *b = error_buf();
    buf_clear(b);
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(b, fmt, ap);
    va_end(ap);
    return code;
}

SleepyErr core_fail_win32(Str what)
{
    DWORD code = GetLastError();
    BUF(sys, 512);
    buf_wrote(&sys, (int)FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code,
                                        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buf_room(&sys),
                                        (DWORD)buf_room_len(&sys), NULL));
    Str text = str_trim(buf_str(&sys));
    if (!code)
        return core_fail(SLEEPY_ERR_FAILED, "%.*ls failed", STR_ARG(what));
    if (!text.len)
        return core_fail(SLEEPY_ERR_FAILED, "%.*ls failed (error %lu)", STR_ARG(what), code);
    return core_fail(SLEEPY_ERR_FAILED, "%.*ls: %.*ls (error %lu)", STR_ARG(what), STR_ARG(text), code);
}

// ---- The log -------------------------------------------------------------------------------

static SRWLOCK log_lock = SRWLOCK_INIT;
static SleepyLogFn log_fn;
static void *log_ctx;

static void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }
static void defer_unlock_shared(SRWLOCK **l) { if (*l) ReleaseSRWLockShared(*l); }

void sleepy_set_log(SleepyLogFn fn, void *ctx)
{
    SRWLOCK *held DEFER(defer_unlock) = &log_lock;
    AcquireSRWLockExclusive(held);
    log_fn = fn;
    log_ctx = ctx;
}

bool core_log_has_sink(void)
{
    SRWLOCK *held DEFER(defer_unlock_shared) = &log_lock;
    AcquireSRWLockShared(held);
    return log_fn != NULL;
}

void core_logf_(int level, const wchar_t *fmt, ...)
{
    BUF(msg, 2048);
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(&msg, fmt, ap);
    va_end(ap);

    SleepyLogFn fn;
    void *ctx;
    {
        SRWLOCK *held DEFER(defer_unlock_shared) = &log_lock;
        AcquireSRWLockShared(held);
        fn = log_fn;
        ctx = log_ctx;
    }
    if (fn) {
        fn(ctx, level, buf_str(&msg));
        return;
    }
    BYTES(text, 6144);
    bytes_put_str(&text, buf_str(&msg));
    bytes_put(&text, "\n", 1);
    DWORD wrote;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.chars, (DWORD)text.len, &wrote, NULL);
}

// ---- Settings ------------------------------------------------------------------------------

static SRWLOCK settings_lock = SRWLOCK_INIT;
static Arena settings_arena;
static SleepySettings settings = {
    .symbol_search_path = STR_INIT(L""),
    .symbol_server = STR_INIT(L""),
    .symbol_cache_dir = STR_INIT(L""),
    .save_minidump_s = -1,
    .throttle = 100,
    .attach_mode = SLEEPY_ATTACH_ALL_THREADS,
};

static SleepyErr apply_settings(const SleepySettings *s)
{
    if (!s)
        return core_fail(SLEEPY_ERR_INVALID, "No settings");
    SleepyErr e = check_str(s->symbol_search_path);
    if (e == SLEEPY_OK)
        e = check_str(s->symbol_server);
    if (e == SLEEPY_OK)
        e = check_str(s->symbol_cache_dir);
    if (e != SLEEPY_OK)
        return e;
    {
        SRWLOCK *held DEFER(defer_unlock) = &settings_lock;
        AcquireSRWLockExclusive(held);
        if (!settings_arena.base && arena_init(&settings_arena, (size_t)1 << 20) != OK)
            return core_fail_memory();
        arena_reset(&settings_arena, 0);
        SleepySettings copy = *s;
        if (str_copy(&settings_arena, s->symbol_search_path, &copy.symbol_search_path) != OK ||
            str_copy(&settings_arena, s->symbol_server, &copy.symbol_server) != OK ||
            str_copy(&settings_arena, s->symbol_cache_dir, &copy.symbol_cache_dir) != OK)
            return core_fail_memory();
        copy.throttle = copy.throttle < 1 ? 1 : copy.throttle > 100 ? 100 : copy.throttle;
        settings = copy;
    }
    return symbols_configure(s);
}

SleepyErr sleepy_init(const SleepySettings *s)
{
    SleepyErr e = apply_settings(s);
    if (e != SLEEPY_OK)
        return e;
    // For the processes of other users and services.
    HANDLE token DEFER(defer_close_handle) = NULL;
    TOKEN_PRIVILEGES privileges = { .PrivilegeCount = 1, .Privileges[0].Attributes = SE_PRIVILEGE_ENABLED };
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token) &&
        LookupPrivilegeValueW(NULL, SE_DEBUG_NAME, &privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(token, FALSE, &privileges, sizeof privileges, NULL, NULL);
    return SLEEPY_OK;
}

SleepyErr sleepy_set_settings(const SleepySettings *s)
{
    return apply_settings(s);
}

void sleepy_get_settings(SleepySettings *out)
{
    SRWLOCK *held DEFER(defer_unlock_shared) = &settings_lock;
    AcquireSRWLockShared(held);
    *out = settings;
}
