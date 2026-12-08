// The process and thread picker: the processes that can be profiled, their threads, CPU use,
// and where threads are (sampled once, for the Location column).
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include "core.h"
#include "sampler.h"
#include "symbols.h"

typedef struct ProcThread {
    unsigned tid;
    int cpu_percent;
    long long cpu_total_ms;
    unsigned long long prev_kernel, prev_user;
    Str name;
} ProcThread;

typedef struct Process {
    unsigned pid;
    bool is64;
    int cpu_percent;
    long long cpu_total_ms;
    unsigned long long prev_kernel, prev_user;
    Str name, path;
    ARRAY(ProcThread) threads;
} Process;

// One refresh's processes, in an arena of their own.
typedef struct ProcList {
    Arena arena;
    ARRAY(Process) processes;
    ARRAY(SleepyProcess) rows;
} ProcList;

// What a locate found: tid -> Str, in an arena of its own.
typedef struct Located {
    Arena arena;
    Table names;
} Located;

struct SleepyPicker {
    Arena arena;                     // holds this struct
    // Every call holds it, but load_symbols and locate only around their reads and writes:
    // they run on a worker while the UI thread goes on calling the others.
    SRWLOCK lock;
    ProcList *list;
    unsigned selected;
    ULONGLONG last_process_tick, last_thread_tick;
    Symbols *symbols;                // the selected process's; a locate holds its own reference
    Located *located;
    bool warned_suspended;
    Arena rows_arena;
    ARRAY(SleepyProcThread) thread_rows;
};

static void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }

static void list_free(ProcList *l)
{
    if (l) {
        Arena a = l->arena;
        arena_release(&a);
    }
}

static void located_free(Located *l)
{
    if (l) {
        Arena a = l->arena;
        arena_release(&a);
    }
}

static Process *find_process(SleepyPicker *p, unsigned pid)
{
    for (int i = 0; p->list && i < p->list->processes.count; i++)
        if (p->list->processes.items[i].pid == pid)
            return &p->list->processes.items[i];
    return NULL;
}

static unsigned long long filetime(FILETIME t)
{
    return ((unsigned long long)t.dwHighDateTime << 32) + t.dwLowDateTime;
}

static void measure_processes(SleepyPicker *p)
{
    ULONGLONG now = GetTickCount64();
    long long diff = (long long)(now - p->last_process_tick);
    p->last_process_tick = now;
    SYSTEM_INFO system;
    GetNativeSystemInfo(&system);
    for (int i = 0; p->list && i < p->list->processes.count; i++) {
        Process *process = &p->list->processes.items[i];
        process->cpu_percent = -1;
        process->cpu_total_ms = -1;
        HANDLE h DEFER(defer_close_handle) = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process->pid);
        FILETIME creation, exit, kernel, user;
        if (!h || !GetProcessTimes(h, &creation, &exit, &kernel, &user))
            continue;
        DWORD_PTR mask = 0, system_mask = 0;
        long long cores = GetProcessAffinityMask(h, &mask, &system_mask) && mask ? __builtin_popcountll(mask)
                                                                                  : system.dwNumberOfProcessors;
        long long busy = (long long)(filetime(kernel) - process->prev_kernel + filetime(user) - process->prev_user);
        process->prev_kernel = filetime(kernel);
        process->prev_user = filetime(user);
        if (diff > 0 && cores > 0)
            process->cpu_percent = (int)((busy / 10000 * 100 / diff) / cores);
        process->cpu_total_ms = (long long)(filetime(kernel) + filetime(user)) / 10000;
    }
}

static void measure_threads(SleepyPicker *p)
{
    ULONGLONG now = GetTickCount64();
    long long diff = (long long)(now - p->last_thread_tick);
    p->last_thread_tick = now;
    Process *process = find_process(p, p->selected);
    for (int i = 0; process && i < process->threads.count; i++) {
        ProcThread *t = &process->threads.items[i];
        t->cpu_percent = -1;
        t->cpu_total_ms = -1;
        HANDLE h DEFER(defer_close_handle) = OpenThread(THREAD_QUERY_INFORMATION, FALSE, t->tid);
        FILETIME creation, exit, kernel, user;
        if (!h || !GetThreadTimes(h, &creation, &exit, &kernel, &user))
            continue;
        long long busy = (long long)(filetime(kernel) - t->prev_kernel + filetime(user) - t->prev_user);
        t->prev_kernel = filetime(kernel);
        t->prev_user = filetime(user);
        if (diff > 0)
            t->cpu_percent = (int)(busy / 10000 * 100 / diff);
        t->cpu_total_ms = (long long)(filetime(kernel) + filetime(user)) / 10000;
    }
}

// The processes that can be profiled (not this one; the ones we may open) and their threads.
static SleepyErr list_processes(ProcList **out)
{
    Arena a;
    if (arena_init(&a, (size_t)1 << 30) != OK)
        return core_fail_memory();
    ProcList *l = ARENA_NEW(&a, ProcList, 1);
    if (!l) {
        arena_release(&a);
        return core_fail_memory();
    }
    l->arena = a;
    array_init(&l->processes, &l->arena);
    array_init(&l->rows, &l->arena);
    Table by_pid;
    table_init(&by_pid, &l->arena, KEY_U64, sizeof(int));

    HANDLE snapshot DEFER(defer_close_handle) = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
    PROCESSENTRY32W pe = { .dwSize = sizeof pe };
    bool ok = true;
    for (BOOL more = Process32FirstW(snapshot, &pe); ok && more; more = Process32NextW(snapshot, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId())   // bad things happen
            continue;
        HANDLE h DEFER(defer_close_handle) = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pe.th32ProcessID);
        if (!h)
            continue;
        BOOL wow64 = FALSE;
        Process p = { .pid = pe.th32ProcessID, .is64 = IsWow64Process(h, &wow64) && !wow64, .cpu_percent = -1,
                      .cpu_total_ms = -1 };
        array_init(&p.threads, &l->arena);
        Path path;
        DWORD n = PATH_CAP;
        path.len = QueryFullProcessImageNameW(h, 0, path.chars, &n) ? (int)n : 0;
        int *slot;
        ok = str_copy(&l->arena, str_from_win32(pe.szExeFile, MAX_PATH), &p.name) == OK &&
             str_copy(&l->arena, path_str(&path), &p.path) == OK && array_push(&l->processes, p) == OK &&
             table_put(&by_pid, KEY_U(p.pid), (void **)&slot) == OK;
        if (ok)
            *slot = l->processes.count - 1;
    }

    THREADENTRY32 te = { .dwSize = sizeof te };
    for (BOOL more = Thread32First(snapshot, &te); ok && more; more = Thread32Next(snapshot, &te)) {
        const int *at = table_get(&by_pid, KEY_U(te.th32OwnerProcessID));
        if (!at)
            continue;
        ProcThread t = { .tid = te.th32ThreadID, .cpu_percent = -1, .cpu_total_ms = -1, .name = STR(L"-") };
        HANDLE h DEFER(defer_close_handle) = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, t.tid);
        PWSTR text;
        if (h && SUCCEEDED(GetThreadDescription(h, &text))) {
            Str name = str_from_win32(text, 4096);
            if (name.len)
                ok = str_copy(&l->arena, name, &t.name) == OK;
            LocalFree(text);
        }
        ok = ok && array_push(&l->processes.items[*at].threads, t) == OK;
    }
    if (!ok) {
        list_free(l);
        return core_fail_memory();
    }
    *out = l;
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_new(SleepyPicker **out)
{
    Arena a;
    if (arena_init(&a, (size_t)1 << 28) != OK)
        return core_fail_memory();
    SleepyPicker *p = ARENA_NEW(&a, SleepyPicker, 1);
    if (!p || arena_init(&p->rows_arena, (size_t)1 << 28) != OK) {
        arena_release(&a);
        return core_fail_memory();
    }
    p->arena = a;
    p->lock = (SRWLOCK)SRWLOCK_INIT;
    array_init(&p->thread_rows, &p->rows_arena);
    *out = p;
    return SLEEPY_OK;
}

void sleepy_picker_free(SleepyPicker *p)
{
    if (!p)
        return;
    list_free(p->list);
    located_free(p->located);
    symbols_free(p->symbols);
    arena_release(&p->rows_arena);
    Arena a = p->arena;
    arena_release(&a);
}

SleepyErr sleepy_picker_refresh(SleepyPicker *p)
{
    ProcList *fresh;
    SleepyErr e = list_processes(&fresh);
    if (e != SLEEPY_OK)
        return e;
    ProcList *old;
    Symbols *dropped = NULL;
    Located *forgotten = NULL;
    {
        SRWLOCK *held DEFER(defer_unlock) = &p->lock;
        AcquireSRWLockExclusive(held);
        old = p->list;
        p->list = fresh;
        if (!find_process(p, p->selected)) {
            p->selected = 0;
            dropped = p->symbols;
            forgotten = p->located;
            p->symbols = NULL;
            p->located = NULL;
        }
        p->last_process_tick = p->last_thread_tick = GetTickCount64();
        measure_processes(p);
        measure_threads(p);
    }
    list_free(old);
    symbols_free(dropped);
    located_free(forgotten);
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_update(SleepyPicker *p)
{
    SRWLOCK *held DEFER(defer_unlock) = &p->lock;
    AcquireSRWLockExclusive(held);
    measure_processes(p);
    measure_threads(p);
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_processes(SleepyPicker *p, SleepyProcesses *out)
{
    SRWLOCK *held DEFER(defer_unlock) = &p->lock;
    AcquireSRWLockExclusive(held);
    *out = (SleepyProcesses){ 0, NULL };
    if (!p->list)
        return SLEEPY_OK;
    array_clear(&p->list->rows);
    for (int i = 0; i < p->list->processes.count; i++) {
        const Process *process = &p->list->processes.items[i];
        SleepyProcess row = { process->pid, process->is64, process->cpu_percent, process->cpu_total_ms, process->name,
                              process->path };
        if (array_push(&p->list->rows, row) != OK)
            return core_fail_memory();
    }
    *out = (SleepyProcesses){ p->list->rows.count, p->list->rows.items };
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_select(SleepyPicker *p, unsigned pid)
{
    Symbols *dropped = NULL;
    Located *forgotten = NULL;
    {
        SRWLOCK *held DEFER(defer_unlock) = &p->lock;
        AcquireSRWLockExclusive(held);
        if (pid && !find_process(p, pid))
            return core_fail(SLEEPY_ERR_NOT_FOUND, "No such process in the list");
        if (pid != p->selected) {
            dropped = p->symbols;
            forgotten = p->located;
            p->symbols = NULL;
            p->located = NULL;
        }
        p->selected = pid;
        p->last_thread_tick = GetTickCount64();
        measure_threads(p);
    }
    symbols_free(dropped);
    located_free(forgotten);
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_threads(SleepyPicker *p, SleepyProcThreads *out)
{
    SRWLOCK *held DEFER(defer_unlock) = &p->lock;
    AcquireSRWLockExclusive(held);
    *out = (SleepyProcThreads){ 0, NULL };
    arena_reset(&p->rows_arena, 0);
    array_init(&p->thread_rows, &p->rows_arena);
    const Process *process = find_process(p, p->selected);
    for (int i = 0; process && i < process->threads.count; i++) {
        const ProcThread *t = &process->threads.items[i];
        // A copy: the next locate replaces what it found.
        const Str *found = p->located ? table_get(&p->located->names, KEY_U(t->tid)) : NULL;
        Str location = STR(L"-");
        SleepyProcThread row = { t->tid, t->cpu_percent, t->cpu_total_ms, t->name, location };
        if ((found && str_copy(&p->rows_arena, *found, &row.location) != OK) || array_push(&p->thread_rows, row) != OK)
            return core_fail_memory();
    }
    *out = (SleepyProcThreads){ p->thread_rows.count, p->thread_rows.items };
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_load_symbols(SleepyPicker *p)
{
    unsigned pid;
    {
        SRWLOCK *held DEFER(defer_unlock) = &p->lock;
        AcquireSRWLockExclusive(held);
        pid = p->selected;
    }
    if (!pid)
        return core_fail(SLEEPY_ERR_NOT_FOUND, "No process selected");
    Symbols *loaded;
    SleepyErr e = symbols_load(pid, false, &loaded);
    if (e != SLEEPY_OK)
        return e;
    {
        SRWLOCK *held DEFER(defer_unlock) = &p->lock;
        AcquireSRWLockExclusive(held);
        if (p->selected == pid) {   // else another process was selected meanwhile
            Symbols *old = p->symbols;
            p->symbols = loaded;
            loaded = old;
        }
    }
    symbols_free(loaded);
    return SLEEPY_OK;
}

SleepyErr sleepy_picker_locate(SleepyPicker *p, const unsigned *tids, int count)
{
    if (count < 0 || (count > 0 && !tids))
        return core_fail(SLEEPY_ERR_INVALID, "Invalid thread list");
    unsigned pid;
    Symbols *symbols = NULL;
    {
        SRWLOCK *held DEFER(defer_unlock) = &p->lock;
        AcquireSRWLockExclusive(held);
        pid = p->selected;
        if (p->symbols)
            symbols = symbols_share(p->symbols);
    }
    Arena a;
    if (arena_init(&a, (size_t)1 << 26) != OK) {
        symbols_free(symbols);
        return core_fail_memory();
    }
    Located *located = ARENA_NEW(&a, Located, 1);
    if (!located) {
        arena_release(&a);
        symbols_free(symbols);
        return core_fail_memory();
    }
    located->arena = a;
    table_init(&located->names, &located->arena, KEY_U64, sizeof(Str));

    BUF(suspended, 256);
    for (int i = 0; pid && symbols && i < count; i++) {
        unsigned long long stack[256];
        int depth;
        if (sampler_stack(symbols, tids[i], stack, COUNTOF(stack), &depth) != SLEEPY_OK) {
            // The thread it suspended could not be resumed: the target is frozen.
            if (!suspended.len)
                buf_put(&suspended, sleepy_last_error());
            continue;
        }
        if (!depth)
            continue;
        // Out of the OS modules to their caller, then to the outermost OS function.
        unsigned long long at = stack[0];
        for (int n = 0; n < depth && sleepy_is_os_module(symbols_module(symbols, stack[n])); n++)
            at = stack[n];
        for (int n = depth - 1; n >= 0; n--) {
            SleepyStr file;
            int line;
            if (sleepy_is_os_function(symbols_function(symbols, stack[n], &file, &line))) {
                at = stack[n];
                break;
            }
        }
        SleepyStr file;
        int line;
        Str name = symbols_function(symbols, at, &file, &line);
        Str *slot;
        if (str_copy(&located->arena, name, &name) == OK && table_put(&located->names, KEY_U(tids[i]), (void **)&slot) == OK)
            *slot = name;
    }
    symbols_free(symbols);

    {
        SRWLOCK *held DEFER(defer_unlock) = &p->lock;
        AcquireSRWLockExclusive(held);
        if (suspended.len && !p->warned_suspended) {
            p->warned_suspended = true;   // once: this runs every second
            core_logf(SLEEPY_LOG_WARNING, "%.*ls", STR_ARG(buf_str(&suspended)));
        }
        if (p->selected == pid) {
            Located *old = p->located;
            p->located = located;
            located = old;
        }
    }
    located_free(located);
    return SLEEPY_OK;
}
