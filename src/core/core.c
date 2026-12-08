// The last error, per thread, and the log, for the core's C.
#include "core.h"

static thread_local wchar_t error_mem[2048];
static thread_local Buf error;

static Buf *error_buf(void)
{
    if (!error.cap)
        error = (Buf){ 0, false, COUNTOF(error_mem), error_mem };
    return &error;
}

void core_error_set(SleepyStr message)
{
    Buf *b = error_buf();
    buf_clear(b);
    buf_put(b, message);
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

void core_logf_(int level, const wchar_t *fmt, ...)
{
    BUF(msg, 2048);
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(&msg, fmt, ap);
    va_end(ap);
    core_log(level, L"%ls", buf_cstr(&msg));
}
