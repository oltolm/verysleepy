// Profiling sessions: launching or attaching, loading symbols, the delay, sampling and saving,
// on a worker thread of the session's own.
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include <stdatomic.h>
#include "core.h"
#include "sampler.h"
#include "symbols.h"

typedef ARRAY(unsigned) Tids;

struct SleepySession {
    Arena arena;                     // holds this struct
    // Options.
    bool launch;
    Buf command_line, working_dir;
    unsigned pid;                    // given, or the launched target's
    bool follow;
    bool explicit_threads;
    Tids tids;
    int delay_s, limit_s;
    SleepyNotifyFn notify;
    void *notify_ctx;

    HANDLE worker;
    atomic_bool cancel, stop, paused, skip;

    SRWLOCK lock;                    // the status
    SleepyState state;
    Buf text;
    int samples, threads_running, permille;
    double elapsed;
    Buf shown;                       // what status hands out
    Path result;
    bool opened;

    HANDLE process;                  // the launched target
    Symbols *symbols;
    Sampler *sampler;
    ULONGLONG last_notify;
    int notified_samples;
};

static void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }

static void changed(SleepySession *s)
{
    s->last_notify = GetTickCount64();
    if (s->notify)
        s->notify(s->notify_ctx);
}

static void set_state(SleepySession *s, SleepyState state, Str text)
{
    {
        SRWLOCK *held DEFER(defer_unlock) = &s->lock;
        AcquireSRWLockExclusive(held);
        s->state = state;
        buf_clear(&s->text);
        buf_put(&s->text, text);
        s->permille = -1;
    }
    changed(s);
}

// Loading fails at first for a fresh process: it has not registered with CSRSS yet.
static SleepyErr load_symbols(SleepySession *s)
{
    for (int retry = 100;; retry--) {
        Sleep(10);
        SleepyErr e = symbols_load(s->pid, false, &s->symbols);
        if (e == SLEEPY_OK || retry == 1)
            return e;
    }
}

static void delay(SleepySession *s)
{
    set_state(s, SLEEPY_STARTING, STR(L"Waiting before the capture"));
    for (ULONGLONG start = GetTickCount64(); GetTickCount64() - start < (ULONGLONG)s->delay_s * 1000;) {
        if (atomic_load(&s->cancel) || atomic_load(&s->skip))
            return;
        Sleep(20);
    }
}

// The threads of the process, in the system's order; the process must be one we may open.
static SleepyErr process_threads(unsigned pid, Arena *a, Tids *out)
{
    HANDLE process DEFER(defer_close_handle) =
        pid == GetCurrentProcessId() ? NULL : OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!process)
        return core_fail(SLEEPY_ERR_NOT_FOUND, "Could not find process %u.", pid);
    array_init(out, a);
    HANDLE snapshot DEFER(defer_close_handle) = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { .dwSize = sizeof te };
    for (BOOL more = Thread32First(snapshot, &te); more; more = Thread32Next(snapshot, &te))
        if (te.th32OwnerProcessID == pid && array_push(out, te.th32ThreadID) != OK)
            return core_fail_memory();
    return SLEEPY_OK;
}

// The threads the attach_mode setting chooses.
static SleepyErr threads_by_attach_mode(SleepySession *s)
{
    Tids all;
    SleepyErr e = process_threads(s->pid, &s->arena, &all);
    if (e != SLEEPY_OK)
        return e;
    SleepySettings settings;
    sleepy_get_settings(&settings);
    array_clear(&s->tids);
    if (!all.count)
        return SLEEPY_OK;
    switch (settings.attach_mode) {
    case SLEEPY_ATTACH_MAIN_THREAD:
        return array_push(&s->tids, all.items[0]) == OK ? SLEEPY_OK : core_fail_memory();
    case SLEEPY_ATTACH_BUSIEST_THREAD: {
        long long most = -1;
        unsigned busiest = 0;
        for (int i = 0; i < all.count; i++) {
            HANDLE h DEFER(defer_close_handle) = OpenThread(THREAD_QUERY_INFORMATION, FALSE, all.items[i]);
            FILETIME creation, exit, kernel, user;
            if (!h || !GetThreadTimes(h, &creation, &exit, &kernel, &user))
                continue;
            long long ms = (long long)((((unsigned long long)kernel.dwHighDateTime << 32) + kernel.dwLowDateTime +
                                        ((unsigned long long)user.dwHighDateTime << 32) + user.dwLowDateTime) / 10000);
            if (most < ms) {
                most = ms;
                busiest = all.items[i];
            }
        }
        return !busiest || array_push(&s->tids, busiest) == OK ? SLEEPY_OK : core_fail_memory();
    }
    default:
        for (int i = 0; i < all.count; i++)
            if (array_push(&s->tids, all.items[i]) != OK)
                return core_fail_memory();
        return SLEEPY_OK;
    }
}

// A process created with DEBUG_ONLY_THIS_PROCESS stops at a breakpoint once the loader has
// mapped its static imports; waiting for that is how we know the module list is worth
// reading. A 32-bit target stops twice: only the second (STATUS_WX86_BREAKPOINT) means its
// own imports are in.
static bool wait_for_loader_breakpoint(DEBUG_EVENT *e, bool wow64)
{
    DWORD loader_breakpoint = wow64 ? 0x4000001F : EXCEPTION_BREAKPOINT;
    while (WaitForDebugEvent(e, 30000)) {
        switch (e->dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT:
            CloseHandle(e->u.CreateProcessInfo.hFile);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            CloseHandle(e->u.LoadDll.hFile);
            break;
        case EXCEPTION_DEBUG_EVENT:
            if (e->u.Exception.ExceptionRecord.ExceptionCode == loader_breakpoint)
                return true;   // still stopped, and the loader is done
            break;
        case EXIT_PROCESS_DEBUG_EVENT:   // it died during startup; no breakpoint is coming
            ContinueDebugEvent(e->dwProcessId, e->dwThreadId, DBG_CONTINUE);
            return false;
        }
        ContinueDebugEvent(e->dwProcessId, e->dwThreadId, DBG_CONTINUE);
    }
    return false;
}

static SleepyErr start_target(SleepySession *s)
{
    // A debugged process gets the debug heap for life, which slows it down and shows up in
    // the profile. The child inherits this; an explicit setting wins.
    if (!GetEnvironmentVariableW(L"_NO_DEBUG_HEAP", NULL, 0))
        SetEnvironmentVariableW(L"_NO_DEBUG_HEAP", L"1");
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION pi = { 0 };
    (void)buf_cstr(&s->command_line);   // CreateProcess wants it writable and terminated
    if (!CreateProcessW(NULL, s->command_line.chars, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL,
                        s->working_dir.len ? buf_cstr(&s->working_dir) : NULL, &si, &pi))
        return core_fail_win32(STR(L"CreateProcess"));
    s->process = pi.hProcess;   // terminated when the session ends
    HANDLE thread DEFER(defer_close_handle) = pi.hThread;
    {
        SRWLOCK *held DEFER(defer_unlock) = &s->lock;
        AcquireSRWLockExclusive(held);
        s->pid = pi.dwProcessId;
    }

    // The target has to outlive the debugging; we only debug it while it starts.
    BOOL wow64 = FALSE;
    IsWow64Process(pi.hProcess, &wow64);
    DEBUG_EVENT e = { 0 };
    if (wait_for_loader_breakpoint(&e, wow64)) {
        DebugSetProcessKillOnExit(FALSE);
        ContinueDebugEvent(e.dwProcessId, e.dwThreadId, DBG_CONTINUE);
    }
    DebugActiveProcessStop(s->pid);

    SleepySettings settings;
    sleepy_get_settings(&settings);
    s->follow = settings.attach_mode == SLEEPY_ATTACH_ALL_THREADS;
    if (s->delay_s == 0) {
        // With all threads, the debugger adds the rest.
        if (array_push(&s->tids, pi.dwThreadId) != OK)
            return core_fail_memory();
    } else {
        delay(s);
        if (atomic_load(&s->cancel))
            return SLEEPY_OK;
        SleepyErr err = threads_by_attach_mode(s);
        if (err != SLEEPY_OK)
            return err;
    }
    return load_symbols(s);
}

static SleepyErr attach_target(SleepySession *s)
{
    if (s->delay_s > 0) {
        delay(s);
        if (atomic_load(&s->cancel))
            return SLEEPY_OK;
    }
    if (s->explicit_threads) {
        Tids all;
        SleepyErr e = process_threads(s->pid, &s->arena, &all);
        if (e != SLEEPY_OK)
            return e;
        for (int i = 0; i < s->tids.count; i++) {
            int j = 0;
            while (j < all.count && all.items[j] != s->tids.items[i])
                j++;
            if (j == all.count)
                return core_fail(SLEEPY_ERR_NOT_FOUND, "Thread %u does not belong to process %u.", s->tids.items[i],
                                 s->pid);
        }
    } else {
        SleepyErr e = threads_by_attach_mode(s);
        if (e != SLEEPY_OK)
            return e;
        SleepySettings settings;
        sleepy_get_settings(&settings);
        s->follow = settings.attach_mode == SLEEPY_ATTACH_ALL_THREADS;
    }
    return load_symbols(s);
}

static SleepyErr sample(SleepySession *s, SleepyState *final)
{
    SleepySettings settings;
    sleepy_get_settings(&settings);
    SamplerOptions o = {
        .pid = s->pid,
        .threads = s->tids.items,
        .thread_count = s->tids.count,
        .follow = s->follow,   // a debugger reports the threads the target starts later
        .cpu_only = settings.cpu_only,
        .throttle = settings.throttle,
        .minidump_s = settings.save_minidump_s,
    };
    SleepyErr e = sampler_start(&o, s->symbols, &s->sampler);
    if (e != SLEEPY_OK)
        return e;
    set_state(s, SLEEPY_SAMPLING, STR(L""));

    SamplerStatus st;
    for (;;) {
        bool ended = sampler_wait(s->sampler, 20);
        sampler_status(s->sampler, &st);
        {
            SRWLOCK *held DEFER(defer_unlock) = &s->lock;
            AcquireSRWLockExclusive(held);
            s->samples = st.samples;
            s->elapsed = st.elapsed_s;
            s->threads_running = st.threads_running;
        }
        if (st.samples != s->notified_samples && GetTickCount64() - s->last_notify >= 250) {
            s->notified_samples = st.samples;
            changed(s);
        }
        if (ended || st.done || st.failed || atomic_load(&s->cancel))
            break;
        sampler_pause(s->sampler, atomic_load(&s->paused));
        if (atomic_load(&s->stop) || st.threads_running <= 0 || (s->limit_s > 0 && st.elapsed_s >= s->limit_s))
            break;
    }
    sampler_stop(s->sampler);
    if (atomic_load(&s->cancel)) {
        *final = SLEEPY_CANCELLED;
        return SLEEPY_OK;
    }

    set_state(s, SLEEPY_SAVING, STR(L""));
    int shown = -1;
    Str shown_stage = STR(L"");
    for (;;) {
        bool ended = sampler_wait(s->sampler, 20);
        sampler_status(s->sampler, &st);
        if (st.permille != shown || !str_eq(st.stage, shown_stage)) {
            shown = st.permille;
            shown_stage = st.stage;
            {
                SRWLOCK *held DEFER(defer_unlock) = &s->lock;
                AcquireSRWLockExclusive(held);
                s->permille = st.permille;
                buf_clear(&s->text);
                buf_put(&s->text, st.stage);
            }
            changed(s);
        }
        if (ended || st.done || st.failed)
            break;
        if (atomic_load(&s->cancel))
            sampler_cancel(s->sampler);
    }
    sampler_wait(s->sampler, INFINITE);
    sampler_status(s->sampler, &st);

    if (atomic_load(&s->cancel))
        *final = SLEEPY_CANCELLED;
    else if (st.failed || !st.done)
        *final = SLEEPY_FAILED;
    else if (path_set(&s->result, sampler_result(s->sampler)) == OK)   // from GetTempFileName
        *final = SLEEPY_DONE;
    return SLEEPY_OK;
}

static DWORD WINAPI session_main(void *p)
{
    SleepySession *s = p;
    SleepyState final = SLEEPY_FAILED;
    SleepyErr e = s->launch ? start_target(s) : attach_target(s);
    if (e == SLEEPY_OK) {
        if (atomic_load(&s->cancel))
            final = SLEEPY_CANCELLED;
        else
            e = sample(s, &final);
    }
    BUF(error, 1024);
    if (e != SLEEPY_OK)
        buf_put(&error, sleepy_last_error());
    else if (final == SLEEPY_FAILED)
        buf_put(&error, STR(L"The capture failed; see the log."));

    if (s->launch && s->process)
        TerminateProcess(s->process, 0);
    sampler_free(s->sampler);   // keeps the result file only if the capture finished
    s->sampler = NULL;
    symbols_free(s->symbols);
    s->symbols = NULL;
    {
        SRWLOCK *held DEFER(defer_unlock) = &s->lock;
        AcquireSRWLockExclusive(held);
        s->state = final;
        buf_clear(&s->text);
        buf_put(&s->text, final == SLEEPY_FAILED ? buf_str(&error) : STR(L""));
        s->permille = -1;
    }
    changed(s);
    return 0;
}

static SleepyErr new_session(SleepyNotifyFn notify, void *ctx, int delay_s, int limit_s, SleepySession **out)
{
    if (delay_s < 0 || limit_s == 0 || limit_s < -1)
        return core_fail(SLEEPY_ERR_INVALID, "Capture time must be at least 1 second.");
    Arena a;
    if (arena_init(&a, (size_t)1 << 24) != OK)
        return core_fail_memory();
    SleepySession *s = ARENA_NEW(&a, SleepySession, 1);
    if (!s) {
        arena_release(&a);
        return core_fail_memory();
    }
    s->arena = a;
    s->notify = notify;
    s->notify_ctx = ctx;
    s->delay_s = delay_s;
    s->limit_s = limit_s;
    s->lock = (SRWLOCK)SRWLOCK_INIT;
    s->state = SLEEPY_STARTING;
    s->permille = -1;
    s->notified_samples = -1;
    array_init(&s->tids, &s->arena);
    if (buf_in_arena(&s->arena, 1024, &s->text) != OK || buf_in_arena(&s->arena, 1024, &s->shown) != OK) {
        sleepy_session_free(s);
        return core_fail_memory();
    }
    *out = s;
    return SLEEPY_OK;
}

static SleepyErr start_worker(SleepySession *s, SleepySession **out)
{
    s->worker = CreateThread(NULL, 0, session_main, s, 0, NULL);
    if (!s->worker) {
        SleepyErr e = core_fail_win32(STR(L"CreateThread"));
        sleepy_session_free(s);
        return e;
    }
    *out = s;
    return SLEEPY_OK;
}

SleepyErr sleepy_session_launch(const SleepyLaunchOptions *options, SleepyNotifyFn notify, void *ctx,
                                SleepySession **out)
{
    if (!options || !out)
        return core_fail(SLEEPY_ERR_INVALID, "Missing arguments");
    SleepyErr e = check_str(options->command_line);
    if (e == SLEEPY_OK)
        e = check_str(options->working_dir);
    if (e != SLEEPY_OK)
        return e;
    if (!options->command_line.len)
        return core_fail(SLEEPY_ERR_INVALID, "No command line");
    SleepySession *s;
    e = new_session(notify, ctx, options->delay_s, options->time_limit_s, &s);
    if (e != SLEEPY_OK)
        return e;
    s->launch = true;
    if (buf_in_arena(&s->arena, options->command_line.len + 1, &s->command_line) != OK ||
        buf_in_arena(&s->arena, options->working_dir.len + 1, &s->working_dir) != OK) {
        sleepy_session_free(s);
        return core_fail_memory();
    }
    buf_put(&s->command_line, options->command_line);
    buf_put(&s->working_dir, options->working_dir);
    return start_worker(s, out);
}

SleepyErr sleepy_session_attach(const SleepyAttachOptions *options, SleepyNotifyFn notify, void *ctx,
                                SleepySession **out)
{
    if (!options || !out || !options->pid)
        return core_fail(SLEEPY_ERR_INVALID, "Missing arguments");
    if (options->thread_count < 0 || (options->thread_count > 0 && !options->threads))
        return core_fail(SLEEPY_ERR_INVALID, "Invalid thread list");
    SleepySession *s;
    SleepyErr e = new_session(notify, ctx, options->delay_s, options->time_limit_s, &s);
    if (e != SLEEPY_OK)
        return e;
    s->pid = options->pid;
    s->follow = options->follow_new_threads;
    s->explicit_threads = options->thread_count > 0;
    for (int i = 0; i < options->thread_count; i++)
        if (array_push(&s->tids, options->threads[i]) != OK) {
            sleepy_session_free(s);
            return core_fail_memory();
        }
    return start_worker(s, out);
}

void sleepy_session_status(SleepySession *s, SleepyStatus *out)
{
    SRWLOCK *held DEFER(defer_unlock) = &s->lock;
    AcquireSRWLockExclusive(held);
    buf_clear(&s->shown);
    buf_put(&s->shown, buf_str(&s->text));
    *out = (SleepyStatus){
        .state = s->state,
        .pid = s->pid,
        .samples = s->samples,
        .elapsed_s = s->elapsed,
        .threads_running = s->threads_running,
        .time_limit_s = s->limit_s,
        .paused = atomic_load(&s->paused),
        .progress_permille = s->permille,
        .text = buf_str(&s->shown),
    };
}

void sleepy_session_pause(SleepySession *s, bool paused)
{
    atomic_store(&s->paused, paused);
}

void sleepy_session_stop(SleepySession *s)
{
    atomic_store(&s->stop, true);
}

void sleepy_session_cancel(SleepySession *s)
{
    atomic_store(&s->cancel, true);
}

void sleepy_session_skip_delay(SleepySession *s)
{
    atomic_store(&s->skip, true);
}

SleepyErr sleepy_session_open_result(SleepySession *s, bool collapse_os, SleepyProgressFn progress, void *ctx,
                                     SleepyCapture **out)
{
    {
        SRWLOCK *held DEFER(defer_unlock) = &s->lock;
        AcquireSRWLockExclusive(held);
        if (s->state != SLEEPY_DONE || s->opened)
            return core_fail(SLEEPY_ERR_STATE, "The session has no result to open");
    }
    SleepyErr e = sleepy_capture_open(path_str(&s->result), collapse_os, progress, ctx, out);
    if (e != SLEEPY_OK)
        return e;
    capture_own_file(*out);
    s->opened = true;
    return SLEEPY_OK;
}

SleepyErr sleepy_session_save_result(SleepySession *s, SleepyStr path)
{
    {
        SRWLOCK *held DEFER(defer_unlock) = &s->lock;
        AcquireSRWLockExclusive(held);
        if (s->state != SLEEPY_DONE || s->opened)
            return core_fail(SLEEPY_ERR_STATE, "The session has no result to save");
    }
    SleepyErr e = check_str(path);
    if (e != SLEEPY_OK)
        return e;
    Path to;
    if (path_set(&to, path) != OK)
        return core_fail(SLEEPY_ERR_INVALID, "The path is too long");
    if (!CopyFileW(path_cstr(&s->result), path_cstr(&to), FALSE))
        return core_fail_win32(STR(L"Could not save profile data"));
    return SLEEPY_OK;
}

void sleepy_session_free(SleepySession *s)
{
    if (!s)
        return;
    atomic_store(&s->cancel, true);
    if (s->worker) {
        WaitForSingleObject(s->worker, INFINITE);
        CloseHandle(s->worker);
    }
    if (!s->opened && s->state == SLEEPY_DONE && s->result.len)
        DeleteFileW(path_cstr(&s->result));
    if (s->process)
        CloseHandle(s->process);
    Arena a = s->arena;
    arena_release(&a);
}
