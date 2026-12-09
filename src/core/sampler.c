// Sampling: each tick suspends the target's threads in turn, walks their stacks and sums the
// interval into a table of call stacks; at the end the capture is written as a zip.
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <timeapi.h>
#include <stdatomic.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
#include "core.h"
#include "sampler.h"
#include "appinfo.h"

enum { MAX_DEPTH = 256 };

#define THREAD_SAMPLE_ACCESS \
    (THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION | THREAD_SET_INFORMATION | SYNCHRONIZE)

// Below this share of the interval, cycles are wakeup noise, not work.
static const double MIN_CPU_ONLY_SHARE = 0.01;

typedef struct Target {
    unsigned tid;
    HANDLE thread;
    unsigned long long prev_cycles;
} Target;

// A sample; its bytes up to addr[depth] are the stacks table's key.
typedef struct Stack {
    unsigned tid;
    unsigned depth;
    unsigned long long addr[MAX_DEPTH];
} Stack;

// Thread cycles tick with the time-stamp counter; its rate is timed against QPC from here.
typedef struct Clock {
    unsigned long long tsc;
    long long qpc;
} Clock;

struct Sampler {
    Arena arena;                     // holds this struct; the sampling thread's
    Symbols *symbols;
    unsigned pid;
    bool follow, cpu_only;
    int throttle, minidump_s;
    Clock clock;
    unsigned seed;                   // the shuffle's
    HANDLE thread;
    ARRAY(Target) targets;
    Table stacks;                    // Stack bytes -> double
    Table names;                     // tid -> Str
    Path file, target_file, minidump;

    // The debugger: its thread reports threads into the filling batch of fresh; the sampling
    // thread takes that batch, leaving the other one filling, adds its threads and empties it.
    // The lock is held only to report a thread and to swap.
    HANDLE debugger;
    HANDLE attached;                 // event: the threads there were at the start are reported
    atomic_bool debugger_stop;
    Arena debug_arena;               // the debugger thread's
    Table known, seen;               // tids, the debugger thread's
    SRWLOCK fresh_lock;              // filling, and the filling batch
    ARRAY(unsigned) fresh[2];        // in debug_arena
    int filling;

    atomic_bool paused, stop, cancel;

    // The status: now is the sampling thread's, and publish hands a copy of it to sampler_status.
    // Each report is the sampling thread's (back), sampler_status's (front) or on its way
    // (middle). publish fills back and exchanges it for middle; sampler_status exchanges front
    // for middle when middle is fresh. middle is the only word both touch, and the latest counts.
    SamplerStatus now;
    int progress_done, progress_total;
    SamplerStatus reports[3];
    int back, front;
    volatile LONG middle;
};

enum { REPORT_FRESH = 4 };   // with a report's index in middle: sampler_status has not taken it

static void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }

static void publish(Sampler *s)
{
    s->now.permille = s->progress_total > 0 ? (int)((long long)s->progress_done * 1000 / s->progress_total) : -1;
    s->reports[s->back] = s->now;
    s->back = InterlockedExchange(&s->middle, s->back | REPORT_FRESH) & 3;
}

static void fail(Sampler *s, Str why)
{
    if (why.len)
        core_logf(SLEEPY_LOG_ERROR, "%.*ls", STR_ARG(why));
    s->now.failed = true;
    publish(s);
}

// ---- One sample --------------------------------------------------------------------------

enum { SKIPPED, SAMPLED, LEFT_SUSPENDED };

// A thread left suspended freezes the target for good, so every way out resumes it.
static void defer_resume(HANDLE *t) { if (*t) ResumeThread(*t); }

// clock: for cpu_only, which weights the sample by the share of the interval the thread ran.
static int sample_thread(Target *t, Symbols *symbols, const Clock *clock, double interval, Stack *stack,
                         double *weight)
{
    bool is64 = symbols_is64(symbols);
    CONTEXT c64;
    WOW64_CONTEXT c32;
    // Can fail now and then, for example with a debugger attached to the target.
    DWORD count = is64 ? SuspendThread(t->thread) : Wow64SuspendThread(t->thread);
    if (count == (DWORD)-1)
        return SKIPPED;
    HANDLE resume DEFER(defer_resume) = t->thread;
    if (count != 0)
        return SKIPPED;

    // The boost gets the thread suspended quickly. On a saturated machine it starves the
    // target, but without it the sample rate collapses.
    int priority = GetThreadPriority(t->thread);
    SetThreadPriority(t->thread, THREAD_PRIORITY_TIME_CRITICAL);
    BOOL got;
    if (is64) {
        c64.ContextFlags = CONTEXT_AMD64 | CONTEXT_FULL;
        got = GetThreadContext(t->thread, &c64);
    } else {
        c32.ContextFlags = WOW64_CONTEXT_i386 | WOW64_CONTEXT_FULL;
        got = Wow64GetThreadContext(t->thread, &c32);
    }
    SetThreadPriority(t->thread, priority);
    if (!got)
        return SKIPPED;
    unsigned long long ip = is64 ? c64.Rip : c32.Eip;
    unsigned long long sp = is64 ? c64.Rsp : c32.Esp;
    unsigned long long bp = is64 ? c64.Rbp : c32.Ebp;

    *weight = interval;
    // Read only once the thread is off the CPU: a running thread's count is stale.
    ULONG64 cycles;
    if (clock && QueryThreadCycleTime(t->thread, &cycles)) {
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        unsigned long long tsc = __builtin_ia32_rdtsc();
        QueryPerformanceFrequency(&freq);
        // The first sample has no interval to measure; its count is the thread's lifetime.
        if (t->prev_cycles == 0 || now.QuadPart <= clock->qpc) {
            t->prev_cycles = cycles;
            return SKIPPED;
        }
        double cycles_per_second = (double)(tsc - clock->tsc) * freq.QuadPart / (now.QuadPart - clock->qpc);
        ULONG64 ran = cycles - t->prev_cycles;
        t->prev_cycles = cycles;
        double share = ran / (interval * cycles_per_second);
        if (share > 1.0)
            share = 1.0;
        if (share < MIN_CPU_ONLY_SHARE)
            return SKIPPED;
        *weight = interval * share;
    }

    STACKFRAME64 frame = { 0 };
    frame.AddrStack.Offset = sp;
    frame.AddrPC.Offset = ip;
    frame.AddrFrame.Offset = bp;
    frame.AddrStack.Mode = frame.AddrPC.Mode = frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrReturn.Offset = ip;
    stack->tid = t->tid;
    stack->depth = 0;
    DWORD machine = is64 ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386;
    void *context = is64 ? (void *)&c64 : (void *)&c32;
    // The first step only fills in the current frame. Callers' frames hold return
    // addresses: step back into the call instruction.
    for (bool first = true;; first = false) {
        if (!first) {
            stack->addr[stack->depth] = stack->depth == 0 ? ip : ip - 1;
            stack->depth++;
        }
        if (!symbols_walk(symbols, machine, t->thread, &frame, context) || stack->depth >= MAX_DEPTH)
            break;
        ip = frame.AddrPC.Offset;
        if (frame.AddrReturn.Offset == 0) {   // the end of the stack
            stack->addr[stack->depth] = stack->depth == 0 ? ip : ip - 1;
            stack->depth++;
            break;
        }
    }

    resume = NULL;
    return ResumeThread(t->thread) == (DWORD)-1 ? LEFT_SUSPENDED : SAMPLED;
}

SleepyErr sampler_stack(Symbols *symbols, unsigned tid, unsigned long long *addrs, int cap, int *depth)
{
    *depth = 0;
    Target t = { tid, OpenThread(THREAD_SAMPLE_ACCESS, FALSE, tid), 0 };
    if (!t.thread)
        return SLEEPY_OK;
    HANDLE close DEFER(defer_close_handle) = t.thread;
    Stack stack;
    double weight;
    int r = sample_thread(&t, symbols, NULL, 0, &stack, &weight);
    if (r == LEFT_SUSPENDED)
        return core_fail(SLEEPY_ERR_FAILED, "Thread %u is left suspended: ResumeThread failed.", tid);
    if (r != SAMPLED || WaitForSingleObject(t.thread, 0) != WAIT_TIMEOUT)
        return SLEEPY_OK;
    *depth = (int)stack.depth < cap ? (int)stack.depth : cap;
    for (int i = 0; i < *depth; i++)
        addrs[i] = stack.addr[i];
    return SLEEPY_OK;
}

// ---- The threads -------------------------------------------------------------------------

// The thread's description, "-" without one.
static Str thread_name(Sampler *s, HANDLE thread)
{
    Str name = STR(L"-");
    PWSTR text;
    if (SUCCEEDED(GetThreadDescription(thread, &text))) {
        Str found = str_from_win32(text, 4096);
        if (found.len && str_copy(&s->arena, found, &found) == OK)
            name = found;
        LocalFree(text);
    }
    return name;
}

static void keep_name(Sampler *s, unsigned tid, Str name)
{
    Str *slot;
    if (table_put(&s->names, KEY_U(tid), (void **)&slot) == OK)
        *slot = name;
}

static void add_target(Sampler *s, unsigned tid, bool complain)
{
    Target t = { tid, OpenThread(THREAD_SAMPLE_ACCESS, FALSE, tid), 0 };
    if (!t.thread) {
        if (complain)
            core_logf(SLEEPY_LOG_ERROR, "Cannot profile thread %u", tid);
        return;
    }
    if (array_push(&s->targets, t) != OK) {
        CloseHandle(t.thread);
        return;
    }
    keep_name(s, tid, thread_name(s, t.thread));
}

// Threads found during the capture are named when found, often before they ran
// SetThreadDescription: a name found later replaces it.
static void rename_target(Sampler *s, const Target *t)
{
    Str name = thread_name(s, t->thread);
    if (!str_eq(name, STR(L"-")))
        keep_name(s, t->tid, name);
}

// ---- The debugger ------------------------------------------------------------------------
// Tracks the target's threads from a thread of its own: as the target's debugger while that
// works, else by polling snapshots. A debuggee stops at every debug event until continued,
// so events are serviced as they come, apart from sampling.

static void report_thread(Sampler *s, unsigned tid)
{
    (void)set_add(&s->known, KEY_U(tid));
    SRWLOCK *held DEFER(defer_unlock) = &s->fresh_lock;
    AcquireSRWLockExclusive(held);
    (void)array_push(&s->fresh[s->filling], tid);
}

static void update_from_snapshot(Sampler *s)
{
    HANDLE snapshot DEFER(defer_close_handle) = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry = { .dwSize = sizeof entry };
    if (!Thread32First(snapshot, &entry))
        return;
    table_clear(&s->seen);
    do {
        if (entry.th32OwnerProcessID != s->pid)
            continue;
        (void)set_add(&s->seen, KEY_U(entry.th32ThreadID));
        if (!table_has(&s->known, KEY_U(entry.th32ThreadID)))
            report_thread(s, entry.th32ThreadID);
    } while (Thread32Next(snapshot, &entry));
    Table known = s->known;
    s->known = s->seen;
    s->seen = known;
}

static DWORD WINAPI debugger_main(void *p)
{
    Sampler *s = p;
    // The thread that attaches is the only one that receives the debug events.
    bool exited = false;
    if (DebugActiveProcess(s->pid)) {
        DebugSetProcessKillOnExit(FALSE);
        // Attaching reports CREATE_PROCESS_DEBUG_EVENT with the main thread, then
        // CREATE_THREAD_DEBUG_EVENT for every other thread, then the DLLs, and stops at
        // EXCEPTION_BREAKPOINT once all of them are known.
        while (!atomic_load(&s->debugger_stop) && !exited) {
            DEBUG_EVENT e;
            if (!WaitForDebugEvent(&e, 50)) {
                if (GetLastError() == ERROR_SEM_TIMEOUT)
                    continue;
                break;   // debugging failed; on to snapshots
            }
            switch (e.dwDebugEventCode) {
            case CREATE_PROCESS_DEBUG_EVENT:
                report_thread(s, e.dwThreadId);
                CloseHandle(e.u.CreateProcessInfo.hFile);
                break;
            case CREATE_THREAD_DEBUG_EVENT:
                report_thread(s, e.dwThreadId);
                break;
            case EXIT_THREAD_DEBUG_EVENT:
                table_remove(&s->known, KEY_U(e.dwThreadId));
                break;
            case LOAD_DLL_DEBUG_EVENT:
                CloseHandle(e.u.LoadDll.hFile);
                break;
            case EXCEPTION_DEBUG_EVENT:
                if (e.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT)
                    SetEvent(s->attached);
                break;
            case EXIT_PROCESS_DEBUG_EVENT:
                exited = true;
                break;
            }
            ContinueDebugEvent(e.dwProcessId, e.dwThreadId, DBG_EXCEPTION_NOT_HANDLED);
            if (e.dwDebugEventCode == RIP_EVENT)
                break;
        }
        DebugActiveProcessStop(s->pid);
    }

    // Not debugging: the target may have a debugger already, or debugging failed.
    if (!atomic_load(&s->debugger_stop) && !exited) {
        update_from_snapshot(s);
        SetEvent(s->attached);
        while (!atomic_load(&s->debugger_stop)) {
            Sleep(50);
            update_from_snapshot(s);
        }
    }
    SetEvent(s->attached);
    return 0;
}

static void take_fresh_threads(Sampler *s)
{
    AcquireSRWLockExclusive(&s->fresh_lock);
    int taken = s->filling;
    s->filling ^= 1;
    ReleaseSRWLockExclusive(&s->fresh_lock);
    for (int i = 0; i < s->fresh[taken].count; i++)
        add_target(s, s->fresh[taken].items[i], false);
    array_clear(&s->fresh[taken]);
}

// ---- Sampling ----------------------------------------------------------------------------

static void sample_all(Sampler *s, double interval)
{
    s->now.elapsed_s += interval;
    // In random order: sampling makes the scheduler reschedule, and in a fixed order it
    // would always favour the first thread and starve the rest.
    for (int i = s->targets.count - 1; i > 0; i--) {
        s->seed ^= s->seed << 13;
        s->seed ^= s->seed >> 17;
        s->seed ^= s->seed << 5;
        int j = (int)(s->seed % (unsigned)(i + 1));
        Target t = s->targets.items[i];
        s->targets.items[i] = s->targets.items[j];
        s->targets.items[j] = t;
    }

    int sampled = 0;
    for (int i = 0; i < s->targets.count; i++) {
        Stack stack;
        double weight;
        int r = sample_thread(&s->targets.items[i], s->symbols, s->cpu_only ? &s->clock : NULL, interval, &stack,
                              &weight);
        if (r == LEFT_SUSPENDED) {
            BUF(why, 128);
            buf_printf(&why, "Thread %u is left suspended: ResumeThread failed.", s->targets.items[i].tid);
            fail(s, buf_str(&why));
            atomic_store(&s->stop, true);
            continue;
        }
        if (r != SAMPLED)
            continue;
        sampled++;
        // Only now that the thread runs again: it may hold a lock an allocation needs.
        if (!stack.depth)
            continue;
        Str key = { (int)((offsetof(Stack, addr) + stack.depth * sizeof stack.addr[0]) / sizeof(wchar_t)),
                    (const wchar_t *)(void *)&stack };
        double *sum;
        if (table_put(&s->stacks, KEY_S(key), (void **)&sum) != OK) {
            fail(s, STR(L"Not enough memory for the call stacks."));
            atomic_store(&s->stop, true);
            break;
        }
        *sum += weight;
    }

    for (int i = 0; i < s->targets.count;) {
        Target *t = &s->targets.items[i];
        if (WaitForSingleObject(t->thread, 0) == WAIT_TIMEOUT) {
            i++;
            continue;
        }
        rename_target(s, t);
        CloseHandle(t->thread);
        *t = array_pop(&s->targets);
    }

    s->now.samples += sampled;
    s->now.threads_running = s->targets.count;   // none: the capture is over
    publish(s);
}

static void sample_loop(Sampler *s)
{
    timeBeginPeriod(1);
    LARGE_INTEGER freq, start, prev, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    prev = start;
    bool minidump_saved = false;
    while (!atomic_load(&s->stop)) {
        bool paused = atomic_load(&s->paused);
        if (paused != s->now.paused) {
            s->now.paused = paused;
            publish(s);
        }
        if (paused) {
            Sleep(100);
            QueryPerformanceCounter(&prev);
            continue;
        }
        if (s->follow)
            take_fresh_threads(s);
        QueryPerformanceCounter(&now);
        double interval = (double)(now.QuadPart - prev.QuadPart) / (double)freq.QuadPart;
        if (!minidump_saved && s->minidump_s >= 0 && now.QuadPart - start.QuadPart >= s->minidump_s * freq.QuadPart) {
            minidump_saved = true;
            SleepyStr path;
            if (symbols_save_minidump(s->symbols, &path) == SLEEPY_OK) {
                (void)path_set(&s->minidump, path);   // from GetTempFileName
            } else {
                Str why = sleepy_last_error();
                core_logf(SLEEPY_LOG_WARNING, "Could not save minidump: %.*ls", STR_ARG(why));
            }
            QueryPerformanceCounter(&prev);
            continue;
        }
        sample_all(s, interval);
        Sleep((DWORD)(100 / s->throttle));
        prev = now;
    }
    timeEndPeriod(1);
}

// ---- Writing the capture -----------------------------------------------------------------

// An entry's text, as UTF-8.
typedef struct Text {
    ARRAY(char) bytes;
    bool failed;
} Text;

static void text_put(Text *t, Str s)
{
    if (!s.len)
        return;
    if (array_reserve(&t->bytes, t->bytes.count + s.len * 3) != OK) {
        t->failed = true;
        return;
    }
    t->bytes.count += WideCharToMultiByte(CP_UTF8, 0, s.chars, s.len, t->bytes.items + t->bytes.count, s.len * 3,
                                          NULL, NULL);
}

#define text_printf(t, fmt, ...) \
    do { BUF(line_, 256); buf_printf(&line_, fmt __VA_OPT__(,) __VA_ARGS__); text_put((t), buf_str(&line_)); } while (0)

// In quotes, with \ and " escaped by a \.
static void text_quoted(Text *t, Str s)
{
    text_put(t, STR(L"\""));
    int from = 0;
    for (int i = 0; i < s.len; i++) {
        if (s.chars[i] != L'\\' && s.chars[i] != L'"')
            continue;
        text_put(t, str_sub(s, from, i - from));
        text_put(t, STR(L"\\"));
        from = i;
    }
    text_put(t, str_sub(s, from, -1));
    text_put(t, STR(L"\""));
}

static size_t zip_write(void *opaque, mz_uint64 offset, const void *buf, size_t n)
{
    OVERLAPPED o = { .Offset = (DWORD)offset, .OffsetHigh = (DWORD)(offset >> 32) };
    DWORD wrote = 0;
    return WriteFile(opaque, buf, (DWORD)n, &wrote, &o) ? wrote : 0;
}

static size_t zip_read(void *opaque, mz_uint64 offset, void *buf, size_t n)
{
    size_t done = 0;
    while (done < n) {
        mz_uint64 at = offset + done;
        OVERLAPPED o = { .Offset = (DWORD)at, .OffsetHigh = (DWORD)(at >> 32) };
        DWORD want = n - done > ((size_t)1 << 30) ? (DWORD)1 << 30 : (DWORD)(n - done), got = 0;
        if (!ReadFile(opaque, (char *)buf + done, want, &got, &o) || !got)
            break;
        done += got;
    }
    return done;
}

static void defer_zip_end(mz_zip_archive *z) { mz_zip_writer_end(z); }

static bool add_entry(mz_zip_archive *zip, const char *name, Text *t)
{
    bool ok = !t->failed && mz_zip_writer_add_mem(zip, name, t->bytes.items, (size_t)t->bytes.count, MZ_DEFAULT_LEVEL);
    array_clear(&t->bytes);
    return ok;
}

static void begin_progress(Sampler *s, Str stage, int total)
{
    s->now.stage = stage;
    s->progress_done = 0;
    s->progress_total = total;
    publish(s);
}

// false: cancelled.
static bool update_progress(Sampler *s)
{
    s->progress_done++;
    publish(s);
    return !atomic_load(&s->cancel);
}

// The stacks in the order the capture lists them: by depth, then addresses, then thread.
static int stack_order(void *ctx, int a, int b)
{
    const Table *stacks = ctx;
    const char *x = (const char *)stacks->keys[a].s.chars, *y = (const char *)stacks->keys[b].s.chars;
    Stack p, q;
    mem_copy(&p, x, offsetof(Stack, addr));
    mem_copy(&q, y, offsetof(Stack, addr));
    if (p.depth != q.depth)
        return p.depth < q.depth ? -1 : 1;
    for (unsigned i = 0; i < p.depth; i++) {
        unsigned long long u, v;
        mem_copy(&u, x + offsetof(Stack, addr) + i * sizeof u, sizeof u);
        mem_copy(&v, y + offsetof(Stack, addr) + i * sizeof v, sizeof v);
        if (u != v)
            return u < v ? -1 : 1;
    }
    return p.tid < q.tid ? -1 : p.tid > q.tid;
}

static int u64_order(void *ctx, int a, int b)
{
    const unsigned long long *v = ctx;
    return v[a] < v[b] ? -1 : v[a] > v[b];
}

// The keys of a KEY_U64 set, sorted.
static Err sorted_keys(const Table *set, Arena *a, unsigned long long **out, int *count)
{
    unsigned long long *keys = ARENA_NEW(a, unsigned long long, set->count + 1);
    int *order = ARENA_NEW(a, int, set->count + 1);
    unsigned long long *sorted = ARENA_NEW(a, unsigned long long, set->count + 1);
    if (!keys || !order || !sorted)
        return ERR_FULL;
    int n = 0;
    for (int i = table_next(set, -1); i >= 0; i = table_next(set, i)) {
        keys[n] = set->keys[i].u;
        order[n] = n;
        n++;
    }
    Err e = sort_ints(order, n, u64_order, keys, a);
    if (e != OK)
        return e;
    for (int i = 0; i < n; i++)
        sorted[i] = keys[order[i]];
    *out = sorted;
    *count = n;
    return OK;
}

static bool save(Sampler *s)
{
    Arena *a = &s->arena;
    Text text = { 0 };
    array_init(&text.bytes, a);

    HANDLE f DEFER(defer_close_handle) = s->file.len ? CreateFileW(path_cstr(&s->file), GENERIC_WRITE, 0, NULL,
                                                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL)
                                                     : INVALID_HANDLE_VALUE;
    mz_zip_archive zip DEFER(defer_zip_end) = { .m_pWrite = zip_write, .m_pIO_opaque = f };
    if (f == INVALID_HANDLE_VALUE || !mz_zip_writer_init(&zip, 0)) {
        fail(s, STR(L"Error writing to file"));
        return false;
    }

    if (s->minidump.len) {
        begin_progress(s, STR(L"Copying minidump"), 100);
        HANDLE dump DEFER(defer_close_handle) = CreateFileW(path_cstr(&s->minidump), GENERIC_READ, FILE_SHARE_READ,
                                                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        LARGE_INTEGER size;
        if (dump != INVALID_HANDLE_VALUE && GetFileSizeEx(dump, &size) &&
            !mz_zip_writer_add_read_buf_callback(&zip, "minidump.dmp", zip_read, dump, (mz_uint64)size.QuadPart, NULL,
                                                 NULL, 0, MZ_DEFAULT_LEVEL, NULL, 0, NULL, 0)) {
            fail(s, STR(L"Error writing to file"));
            return false;
        }
    }

    begin_progress(s, STR(L"Saving stats"), 100);
    static const wchar_t *const days[] = { L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat" };
    static const wchar_t *const months[] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                             L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
    SYSTEMTIME now;
    GetLocalTime(&now);
    text_put(&text, STR(L"Filename: "));
    text_put(&text, s->target_file.len ? path_str(&s->target_file) : STR(L"?"));
    text_printf(&text, "\r\nDuration: %f\r\n", s->now.elapsed_s);
    text_printf(&text, "Date: %ls %ls %02d %02d:%02d:%02d %d\r\n", days[now.wDayOfWeek % 7], months[(now.wMonth + 11) % 12],
                now.wDay, now.wHour, now.wMinute, now.wSecond, now.wYear);
    text_printf(&text, "Samples: %d\r\n", s->now.samples);
    if (!add_entry(&zip, "Stats.txt", &text)) {
        fail(s, STR(L"Error writing to file"));
        return false;
    }

    begin_progress(s, STR(L"Summarizing results"), 0);
    Table addresses, tids;
    set_init(&addresses, a, KEY_U64);
    set_init(&tids, a, KEY_U64);
    ARRAY(int) order;
    array_init(&order, a);
    for (int i = table_next(&s->stacks, -1); i >= 0; i = table_next(&s->stacks, i)) {
        Stack stack;
        Str key = s->stacks.keys[i].s;
        mem_copy(&stack, key.chars, (size_t)key.len * sizeof(wchar_t));
        bool ok = array_push(&order, i) == OK && set_add(&tids, KEY_U(stack.tid)) == OK;
        for (unsigned d = 0; ok && d < stack.depth; d++)
            ok = set_add(&addresses, KEY_U(stack.addr[d])) == OK;
        if (!ok) {
            fail(s, STR(L"Not enough memory to write the capture."));
            return false;
        }
    }
    unsigned long long *addrs, *threads;
    int addr_count, thread_count;
    if (sort_ints(order.items, order.count, stack_order, &s->stacks, a) != OK ||
        sorted_keys(&addresses, a, &addrs, &addr_count) != OK || sorted_keys(&tids, a, &threads, &thread_count) != OK) {
        fail(s, STR(L"Not enough memory to write the capture."));
        return false;
    }

    begin_progress(s, STR(L"Querying and saving symbols"), addr_count);
    for (int i = 0; i < addr_count; i++) {
        SleepyStr file, module;
        int line;
        text_printf(&text, "%#llx ", addrs[i]);
        module = symbols_module(s->symbols, addrs[i]);
        text_quoted(&text, module);
        text_put(&text, STR(L" "));
        text_quoted(&text, symbols_function(s->symbols, addrs[i], &file, &line));
        text_put(&text, STR(L" "));
        text_quoted(&text, file);
        text_printf(&text, " %d\r\n", line);
        if (!update_progress(s)) {
            fail(s, STR(L""));
            return false;
        }
    }
    if (!add_entry(&zip, "Symbols.txt", &text)) {
        fail(s, STR(L"Error writing to file"));
        return false;
    }

    begin_progress(s, STR(L"Saving callstacks"), order.count);
    for (int i = 0; i < order.count;) {
        Stack stack;
        Str key = s->stacks.keys[order.items[i]].s;
        mem_copy(&stack, key.chars, (size_t)key.len * sizeof(wchar_t));
        for (unsigned d = 0; d < stack.depth; d++)
            text_printf(&text, " %#llx", stack.addr[d]);
        text_put(&text, STR(L"\r\n"));
        // A pair of thread and weight for each thread with the same stack.
        int first = i, after_tid = offsetof(Stack, depth) / sizeof(wchar_t);
        do {
            Stack same;
            Str k = s->stacks.keys[order.items[i]].s;
            mem_copy(&same, k.chars, offsetof(Stack, addr));
            text_printf(&text, " %u %g", same.tid, *(const double *)table_value(&s->stacks, order.items[i]));
            i++;
        } while (i < order.count && str_eq(str_sub(s->stacks.keys[order.items[i]].s, after_tid, -1), str_sub(key, after_tid, -1)));
        text_put(&text, STR(L"\r\n"));
        for (int done = first; done < i; done++)
            if (!update_progress(s)) {
                fail(s, STR(L""));
                return false;
            }
    }
    if (!add_entry(&zip, "Callstacks.txt", &text)) {
        fail(s, STR(L"Error writing to file"));
        return false;
    }

    begin_progress(s, STR(L"Saving threads"), thread_count);
    for (int i = 0; i < thread_count; i++) {
        const Str *found = table_get(&s->names, KEY_U(threads[i]));
        Str name = found ? *found : STR(L"");
        text_printf(&text, "%u\r\n", (unsigned)threads[i]);
        // One name per line: a line break inside one would shift every pair after it.
        int from = 0;
        for (int c = 0; c < name.len; c++) {
            if (name.chars[c] != L'\r' && name.chars[c] != L'\n')
                continue;
            text_put(&text, str_sub(name, from, c - from));
            text_put(&text, STR(L" "));
            from = c + 1;
        }
        text_put(&text, str_sub(name, from, -1));
        text_put(&text, STR(L"\r\n"));
        if (!update_progress(s)) {
            fail(s, STR(L""));
            return false;
        }
    }
    if (!add_entry(&zip, "Threads.txt", &text)) {
        fail(s, STR(L"Error writing to file"));
        return false;
    }

    // FORMAT_VERSION changes when the format does, so older versions do not misread it.
    text_put(&text, STR(L"" FORMAT_VERSION "\r\n"));
    if (!add_entry(&zip, "Version " FORMAT_VERSION " required", &text) || !mz_zip_writer_finalize_archive(&zip)) {
        fail(s, STR(L"Error writing to file"));
        return false;
    }
    return true;
}

// ---- The sampler -------------------------------------------------------------------------

static DWORD WINAPI sampler_main(void *p)
{
    Sampler *s = p;
    if (s->follow) {
        s->debugger = CreateThread(NULL, 0, debugger_main, s, 0, NULL);
        // A frozen target never reaches the attach breakpoint; go on with what there is.
        if (s->debugger)
            WaitForSingleObject(s->attached, 5000);
    }

    sample_loop(s);

    for (int i = 0; i < s->targets.count; i++)
        rename_target(s, &s->targets.items[i]);
    if (s->debugger) {
        atomic_store(&s->debugger_stop, true);
        WaitForSingleObject(s->debugger, INFINITE);
        CloseHandle(s->debugger);
        s->debugger = NULL;
    }
    if (atomic_load(&s->cancel))
        return 0;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    bool saved = save(s);
    if (s->minidump.len) {
        DeleteFileW(path_cstr(&s->minidump));
        s->minidump.len = 0;
    }
    s->now.done = saved;
    publish(s);
    return 0;
}

SleepyErr sampler_start(const SamplerOptions *o, Symbols *symbols, Sampler **out)
{
    Arena a;
    if (arena_init(&a, (size_t)1 << 36) != OK)
        return core_fail_memory();
    Sampler *s = ARENA_NEW(&a, Sampler, 1);
    if (!s) {
        arena_release(&a);
        return core_fail_memory();
    }
    s->arena = a;
    s->symbols = symbols;
    s->pid = o->pid;
    s->follow = o->follow;
    s->cpu_only = o->cpu_only;
    s->throttle = o->throttle < 1 ? 1 : o->throttle > 100 ? 100 : o->throttle;
    s->minidump_s = o->minidump_s;
    s->fresh_lock = (SRWLOCK)SRWLOCK_INIT;
    s->now.stage = STR(L"");
    s->middle = 1;
    s->back = 2;
    array_init(&s->targets, &s->arena);
    table_init(&s->stacks, &s->arena, KEY_STR, sizeof(double));
    table_init(&s->names, &s->arena, KEY_U64, sizeof(Str));
    if (arena_init(&s->debug_arena, (size_t)1 << 30) != OK) {
        sampler_free(s);
        return core_fail_memory();
    }
    set_init(&s->known, &s->debug_arena, KEY_U64);
    set_init(&s->seen, &s->debug_arena, KEY_U64);
    array_init(&s->fresh[0], &s->debug_arena);
    array_init(&s->fresh[1], &s->debug_arena);
    s->attached = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s->attached) {
        SleepyErr e = core_fail_win32(STR(L"CreateEvent"));
        sampler_free(s);
        return e;
    }

    if (!s->follow)
        for (int i = 0; i < o->thread_count; i++)
            add_target(s, o->threads[i], true);
    s->now.threads_running = o->thread_count;
    publish(s);

    // The image's path now: a target that runs to completion is gone when the capture is written.
    HANDLE process DEFER(defer_close_handle) =
        OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, s->pid);
    if (process)
        s->target_file.len = (int)GetModuleFileNameExW(process, NULL, s->target_file.chars, PATH_CAP);

    Path dir;
    dir.len = (int)GetTempPathW(PATH_CAP, dir.chars);
    if (dir.len && dir.len < PATH_CAP && GetTempFileNameW(path_cstr(&dir), L"slp", 0, s->file.chars))
        s->file.len = str_from_win32(s->file.chars, PATH_CAP).len;

    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    s->clock = (Clock){ __builtin_ia32_rdtsc(), qpc.QuadPart };
    s->seed = (unsigned)s->clock.tsc | 1;

    s->thread = CreateThread(NULL, 0, sampler_main, s, CREATE_SUSPENDED, NULL);
    if (!s->thread) {
        SleepyErr e = core_fail_win32(STR(L"CreateThread"));
        sampler_free(s);
        return e;
    }
    SetThreadPriority(s->thread, THREAD_PRIORITY_TIME_CRITICAL);
    ResumeThread(s->thread);
    *out = s;
    return SLEEPY_OK;
}

void sampler_status(Sampler *s, SamplerStatus *out)
{
    if (s->middle & REPORT_FRESH)   // only this exchange clears it
        s->front = InterlockedExchange(&s->middle, s->front) & 3;
    *out = s->reports[s->front];
}

bool sampler_wait(Sampler *s, unsigned ms)
{
    return WaitForSingleObject(s->thread, ms) == WAIT_OBJECT_0;
}

void sampler_pause(Sampler *s, bool paused)
{
    atomic_store(&s->paused, paused);
}

void sampler_stop(Sampler *s)
{
    atomic_store(&s->stop, true);
}

void sampler_cancel(Sampler *s)
{
    atomic_store(&s->cancel, true);
    atomic_store(&s->stop, true);
}

SleepyStr sampler_result(Sampler *s)
{
    return s->now.done ? path_str(&s->file) : STR(L"");
}

void sampler_free(Sampler *s)
{
    if (!s)
        return;
    sampler_cancel(s);
    if (s->thread) {
        WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
    }
    for (int i = 0; i < s->targets.count; i++)
        CloseHandle(s->targets.items[i].thread);
    if (s->attached)
        CloseHandle(s->attached);
    if (s->minidump.len)
        DeleteFileW(path_cstr(&s->minidump));
    if (!s->now.done && s->file.len)
        DeleteFileW(path_cstr(&s->file));
    if (s->debug_arena.base)
        arena_release(&s->debug_arena);
    Arena a = s->arena;
    arena_release(&a);
}
