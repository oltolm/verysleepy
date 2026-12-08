// A live process's symbols through dbghelp: modules, function names, source lines, the stack
// walk and minidumps. The dbghelp is Dr. MinGW's build (DWARF and PDB) or, under Wine, Wine's.
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <stdatomic.h>
#include "core.h"
#include "symbols.h"
#include "appinfo.h"

// The functions we use, from the build chosen at run time.
typedef struct DbgHelp {
    const wchar_t *file;
    const wchar_t *what;   // for the warning when it is missing
    bool loaded;
    BOOL (WINAPI *StackWalk64)(DWORD, HANDLE, HANDLE, LPSTACKFRAME64, PVOID, PREAD_PROCESS_MEMORY_ROUTINE64,
                               PFUNCTION_TABLE_ACCESS_ROUTINE64, PGET_MODULE_BASE_ROUTINE64,
                               PTRANSLATE_ADDRESS_ROUTINE64);
    PVOID (WINAPI *SymFunctionTableAccess64)(HANDLE, DWORD64);
    DWORD64 (WINAPI *SymGetModuleBase64)(HANDLE, DWORD64);
    BOOL (WINAPI *SymCleanup)(HANDLE);
    BOOL (WINAPI *SymEnumerateModulesW64)(HANDLE, PSYM_ENUMMODULES_CALLBACKW64, PVOID);
    BOOL (WINAPI *SymSetSearchPathW)(HANDLE, PCWSTR);
    BOOL (WINAPI *SymInitializeW)(HANDLE, PCWSTR, BOOL);
    DWORD (WINAPI *SymSetOptions)(DWORD);
    DWORD (WINAPI *SymGetOptions)(void);
    BOOL (WINAPI *SymFromAddrW)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFOW);
    BOOL (WINAPI *SymGetLineFromAddrW64)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINEW64);
    BOOL (WINAPI *SymRegisterCallbackW64)(HANDLE, PSYMBOL_REGISTERED_CALLBACK64, ULONG64);
    BOOL (WINAPI *SymRefreshModuleList)(HANDLE);
    void (WINAPI *SymSetDbgPrint)(void (*fn)(const char *));   // Wine's own
    BOOL (WINAPI *MiniDumpWriteDump)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                     PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
} DbgHelp;

static DbgHelp dbghelp_drmingw = { .file = L"dbghelpdr.dll", .what = L"Dr. MinGW debug information" };
static DbgHelp dbghelp_wine = { .file = L"dbghelpw.dll", .what = L"Wine debug information" };
// Compiled as 64-bit code with 32-bit definitions: the plain Wine build assumes 64-bit targets.
static DbgHelp dbghelp_wine_wow64 = { .file = L"dbghelpw_wow64.dll", .what = L"WoW64 Wine debug information" };

#define IMPORT(d, m, name) ((d)->name = (typeof((d)->name))(void (*)(void))GetProcAddress((m), #name))

static void dbghelp_load(DbgHelp *d)
{
    if (d->loaded)
        return;
    HMODULE m = LoadLibraryW(d->file);
    if (!m) {
        DWORD code = GetLastError();
        BUF(sys, 512);
        buf_wrote(&sys, (int)FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0,
                                            buf_room(&sys), (DWORD)buf_room_len(&sys), NULL));
        Str text = str_trim(buf_str(&sys));
        if (text.len)
            CharLowerBuffW((wchar_t *)text.chars, 1);
        core_logf(SLEEPY_LOG_WARNING, "Could not load %ls: %.*ls\n%ls will be unavailable.", d->file, STR_ARG(text), d->what);
        return;
    }
    IMPORT(d, m, StackWalk64);
    IMPORT(d, m, SymFunctionTableAccess64);
    IMPORT(d, m, SymGetModuleBase64);
    IMPORT(d, m, SymCleanup);
    IMPORT(d, m, SymEnumerateModulesW64);
    IMPORT(d, m, SymSetSearchPathW);
    IMPORT(d, m, SymInitializeW);
    IMPORT(d, m, SymSetOptions);
    IMPORT(d, m, SymGetOptions);
    IMPORT(d, m, SymFromAddrW);
    IMPORT(d, m, SymGetLineFromAddrW64);
    IMPORT(d, m, SymRegisterCallbackW64);
    IMPORT(d, m, SymRefreshModuleList);
    IMPORT(d, m, SymSetDbgPrint);
    IMPORT(d, m, MiniDumpWriteDump);
    d->loaded = true;
}

// ---- Settings and the log ------------------------------------------------------------------

static SRWLOCK settings_lock = SRWLOCK_INIT;
static Arena settings_arena;
static Str search_path, cache_dir, server;
static bool use_server, use_wine;

static void defer_unlock_shared(SRWLOCK **l) { if (*l) ReleaseSRWLockShared(*l); }
static void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }

SleepyErr symbols_configure(const SleepySettings *settings)
{
    SleepyErr e = check_str(settings->symbol_search_path);
    if (e == SLEEPY_OK)
        e = check_str(settings->symbol_cache_dir);
    if (e == SLEEPY_OK)
        e = check_str(settings->symbol_server);
    if (e != SLEEPY_OK)
        return e;
    {
        SRWLOCK *held DEFER(defer_unlock) = &settings_lock;
        AcquireSRWLockExclusive(held);
        if (!settings_arena.base && arena_init(&settings_arena, (size_t)1 << 20) != OK)
            return core_fail_memory();
        arena_reset(&settings_arena, 0);
        if (str_copy(&settings_arena, settings->symbol_search_path, &search_path) != OK ||
            str_copy(&settings_arena, settings->symbol_cache_dir, &cache_dir) != OK ||
            str_copy(&settings_arena, settings->symbol_server, &server) != OK) {
            search_path = cache_dir = server = STR(L"");
            return core_fail_memory();
        }
        use_server = settings->use_symbol_server;
        use_wine = settings->use_wine;
        dbghelp_load(&dbghelp_drmingw);
        if (use_wine) {
            dbghelp_load(&dbghelp_wine);
            dbghelp_load(&dbghelp_wine_wow64);
        }
    }
    return SLEEPY_OK;
}

void symbols_path(Buf *b, bool download)
{
    SRWLOCK *held DEFER(defer_unlock_shared) = &settings_lock;
    AcquireSRWLockShared(held);
    if (search_path.len) {
        if (b->len)
            buf_putc(b, L';');
        buf_put(b, search_path);
    }
    if (use_server) {
        if (b->len)
            buf_putc(b, L';');
        buf_printf(b, "SRV*%.*ls", STR_ARG(cache_dir));
        if (download)
            buf_printf(b, "*%.*ls", STR_ARG(server));
    }
}

// sleepy_download_symbols's progress, while it runs.
static _Atomic(Progress *) download;

// The symbol engine's diagnostics: to the log as INFO when something reads it (they would
// flood stderr), and to the download's progress.
static void symbols_log(Str text)
{
    if (core_log_has_sink())
        core_logf(SLEEPY_LOG_INFO, "%.*ls", STR_ARG(text));
    Progress *p = atomic_load(&download);
    if (p)
        progress_report(*p, text, 0, 0);
}

static BOOL CALLBACK on_dbghelp_event(HANDLE process, ULONG action, ULONG64 data, ULONG64 ctx)
{
    (void)process, (void)ctx;
    if (action != CBA_DEBUG_INFO)
        return FALSE;
    symbols_log(str_from_win32((const wchar_t *)(UINT_PTR)data, 1 << 20));
    return TRUE;
}

static void on_wine_print(const char *msg)
{
    static bool line_start = true;
    if (!msg || !*msg)
        return;
    if (line_start)
        symbols_log(STR(L"WINE: "));
    int n = 0;
    while (msg[n])
        n++;
    line_start = msg[n - 1] == '\n';
    BUF(text, 2048);
    buf_wrote(&text, MultiByteToWideChar(CP_ACP, 0, msg, n, buf_room(&text), buf_room_len(&text) - 1));
    symbols_log(buf_str(&text));
}

// ---- A process's symbols ---------------------------------------------------------------------

typedef struct Module {
    unsigned long long base, size;   // size 0: unknown
    Str name;
} Module;

typedef struct Line {
    Str file;
    int line;
} Line;

enum { NAME_ROOM = 1024 };   // SYMBOL_INFOW with its name, as dbghelp fills it

struct Symbols {
    Arena arena;                     // holds this struct
    atomic_int refs;
    HANDLE process;                  // the handle dbghelp keys its state on
    bool is64;
    bool initialized;
    DbgHelp *dbghelp;
    ARRAY(Module) modules;           // by base
    Table names;                     // address -> Str, for addresses in a module
    Table lines;                     // address -> Line, likewise
    SYMBOL_INFOW *info REGION_IN(arena);
    Buf text;                        // a result made up on the spot
    Path minidump;
};

static Err add_module(Symbols *s, unsigned long long base, Str name, unsigned long long size)
{
    Module m = { base, size, { 0, L"" } };
    if (str_copy(&s->arena, name, &m.name) != OK || array_push(&s->modules, m) != OK)
        return ERR_FULL;
    int at = s->modules.count - 1;
    for (; at > 0 && s->modules.items[at - 1].base > base; at--)
        s->modules.items[at] = s->modules.items[at - 1];
    s->modules.items[at] = m;
    return OK;
}

static BOOL CALLBACK on_module(PCWSTR name, DWORD64 base, PVOID ctx)
{
    return add_module(ctx, base, str_from_win32(name, PATH_CAP), 0) == OK;
}

static unsigned long long module_size(Symbols *s, unsigned long long base)
{
    MODULEINFO info;
    return GetModuleInformation(s->process, (HMODULE)(UINT_PTR)base, &info, sizeof info) ? info.SizeOfImage : 0;
}

Symbols *symbols_share(Symbols *s)
{
    atomic_fetch_add(&s->refs, 1);
    return s;
}

void symbols_free(Symbols *s)
{
    if (!s || atomic_fetch_sub(&s->refs, 1) != 1)
        return;
    if (s->initialized)
        s->dbghelp->SymCleanup(s->process);
    if (s->process)
        CloseHandle(s->process);
    Arena a = s->arena;
    arena_release(&a);
}

SleepyErr symbols_load(unsigned pid, bool download, Symbols **out)
{
    Arena a;
    if (arena_init(&a, (size_t)1 << 30) != OK)
        return core_fail_memory();
    Symbols *s = ARENA_NEW(&a, Symbols, 1);
    if (!s) {
        arena_release(&a);
        return core_fail_memory();
    }
    s->arena = a;
    atomic_store(&s->refs, 1);
    array_init(&s->modules, &s->arena);
    table_init(&s->names, &s->arena, KEY_U64, sizeof(Str));
    table_init(&s->lines, &s->arena, KEY_U64, sizeof(Line));
    s->info = arena_push(&s->arena, NAME_ROOM, _Alignof(SYMBOL_INFOW));
    Buf sympath;
    if (!s->info || buf_in_arena(&s->arena, 64, &s->text) != OK || buf_in_arena(&s->arena, 32768, &sympath) != OK) {
        symbols_free(s);
        return core_fail_memory();
    }
    s->process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    SYSTEM_INFO system;
    GetNativeSystemInfo(&system);
    BOOL wow64 = FALSE;
    s->is64 = system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 && s->process &&
              IsWow64Process(s->process, &wow64) && !wow64;

    // The program's own folder first: for an EXE copied somewhere with its PDB.
    Path exe;
    DWORD n = PATH_CAP;
    exe.len = s->process && QueryFullProcessImageNameW(s->process, 0, exe.chars, &n) ? (int)n : 0;
    if (!exe.len && s->process)
        exe.len = (int)GetModuleFileNameExW(s->process, NULL, exe.chars, PATH_CAP);
    int slash = str_rfind_char(path_str(&exe), L'\\');
    if (slash > 0) {
        buf_putc(&sympath, L';');
        buf_put(&sympath, str_sub(path_str(&exe), 0, slash == 2 && exe.chars[1] == L':' ? 3 : slash));
    }
    symbols_path(&sympath, download);

    {
        SRWLOCK *held DEFER(defer_unlock) = &settings_lock;
        AcquireSRWLockExclusive(held);
        s->dbghelp = !use_wine ? &dbghelp_drmingw : s->is64 ? &dbghelp_wine : &dbghelp_wine_wow64;
    }
    DbgHelp *d = s->dbghelp;
    if (!d->loaded) {
        symbols_free(s);
        return core_fail(SLEEPY_ERR_FAILED, "%ls could not be loaded, so no call stacks can be recorded.", d->file);
    }

    DWORD options = d->SymGetOptions() | SYMOPT_LOAD_LINES | SYMOPT_DEBUG;
    if (!s->is64)
        options |= SYMOPT_INCLUDE_32BIT_MODULES;
    d->SymSetOptions(options);
    if (d->SymSetDbgPrint)
        d->SymSetDbgPrint(on_wine_print);

    // Enumeration sometimes finds no modules, without an error, early in a process's life;
    // a little later it does.
    for (int tries = 0; tries < 4; tries++) {
        const wchar_t *step = NULL;
        if (!d->SymInitializeW(s->process, L"", FALSE))
            step = L"SymInitialize";
        s->initialized = !step;
        if (!step) {
            d->SymRegisterCallbackW64(s->process, on_dbghelp_event, 0);
            // Loading the modules here rather than in SymInitialize lets the callback report it.
            if (!d->SymSetSearchPathW(s->process, buf_cstr(&sympath)))
                step = L"SymSetSearchPathW";
            else if (!d->SymRefreshModuleList(s->process))
                step = L"SymRefreshModuleList";
            else if (!d->SymEnumerateModulesW64(s->process, on_module, s))
                step = L"SymEnumerateModules64";
        }
        if (step) {
            SleepyErr err = core_fail_win32(str_from_win32(step, 64));
            symbols_free(s);
            return err;
        }
        if (s->modules.count)
            break;
        Sleep(100);
        d->SymCleanup(s->process);
        s->initialized = false;
    }
    symbols_log(STR(L"\nFinished.\n"));

    // The Dr. MinGW build reads DWARF and PE symbols on the first query in a module. The
    // capture is written after the target may have exited, so ask once per module now. And
    // learn each module's size from the loader, which knows it even when symbols failed.
    for (int i = 0; i < s->modules.count; i++) {
        Module *m = &s->modules.items[i];
        DWORD64 displacement = 0;
        s->info->SizeOfStruct = sizeof(SYMBOL_INFOW);
        s->info->MaxNameLen = (NAME_ROOM - sizeof(SYMBOL_INFOW)) / sizeof(WCHAR) - 1;
        d->SymFromAddrW(s->process, m->base, &displacement, s->info);
        m->size = module_size(s, m->base);
    }
    *out = s;
    return SLEEPY_OK;
}

bool symbols_is64(Symbols *s)
{
    return s->is64;
}

bool symbols_walk(Symbols *s, DWORD machine, HANDLE thread, STACKFRAME64 *frame, void *context)
{
    return s->dbghelp->StackWalk64(machine, s->process, thread, frame, context, NULL, s->dbghelp->SymFunctionTableAccess64,
                                   s->dbghelp->SymGetModuleBase64, NULL);
}

// The module with the address: the nearest below it, if the address is within its size (when
// known); else asks the process, for one loaded since the symbols were, and keeps it.
static const Module *module_at(Symbols *s, unsigned long long address)
{
    const Module *m = NULL;
    for (int i = 0; i < s->modules.count && s->modules.items[i].base <= address; i++)
        m = &s->modules.items[i];
    if (m && (!m->size || address < m->base + m->size))
        return m;

    MEMORY_BASIC_INFORMATION region;
    if (!VirtualQueryEx(s->process, (LPCVOID)(UINT_PTR)address, &region, sizeof region) || region.Type != MEM_IMAGE)
        return NULL;
    Path file;
    file.len = (int)GetModuleFileNameExW(s->process, (HMODULE)region.AllocationBase, file.chars, PATH_CAP);
    if (!file.len)
        return NULL;
    Str name = str_sub(path_str(&file), str_rfind_char(path_str(&file), L'\\') + 1, -1);
    int dot = str_rfind_char(name, L'.');
    if (dot >= 0)
        name.len = dot;
    unsigned long long base = (UINT_PTR)region.AllocationBase;
    if (add_module(s, base, name, module_size(s, base)) != OK)
        return NULL;
    for (int i = 0; i < s->modules.count; i++)
        if (s->modules.items[i].base == base)
            return &s->modules.items[i];
    return NULL;
}

SleepyStr symbols_module(Symbols *s, unsigned long long address)
{
    const Module *m = module_at(s, address);
    return m ? m->name : STR(L"");
}

SleepyStr symbols_function(Symbols *s, unsigned long long address, SleepyStr *file, int *line)
{
    *file = STR(L"");
    *line = 0;
    const Module *m = module_at(s, address);
    DbgHelp *d = s->dbghelp;
    Str name;
    const Str *cached = m ? table_get(&s->names, KEY_U(address)) : NULL;
    if (cached) {
        name = *cached;
    } else {
        DWORD64 displacement = 0;
        s->info->SizeOfStruct = sizeof(SYMBOL_INFOW);
        s->info->MaxNameLen = (NAME_ROOM - sizeof(SYMBOL_INFOW)) / sizeof(WCHAR) - 1;
        if (!d->SymFromAddrW(s->process, address, &displacement, s->info)) {
            buf_clear(&s->text);
            if (s->is64)
                buf_printf(&s->text, "[%016llX]", address);
            else
                buf_printf(&s->text, "[%08X]", (unsigned)address);
            return buf_str(&s->text);
        }
        name = str_from_win32(s->info->Name, (int)s->info->MaxNameLen);
        Str *slot;
        if (m && str_copy(&s->arena, name, &name) == OK && table_put(&s->names, KEY_U(address), (void **)&slot) == OK)
            *slot = name;
    }

    const Line *known = m ? table_get(&s->lines, KEY_U(address)) : NULL;
    if (known) {
        *file = known->file;
        *line = known->line;
        return name;
    }
    DWORD displacement;
    IMAGEHLP_LINEW64 info = { .SizeOfStruct = sizeof info };
    Line found = { STR(L"[unknown]"), 0 };
    if (d->SymGetLineFromAddrW64(s->process, address, &displacement, &info) &&
        str_copy(&s->arena, str_from_win32(info.FileName, 1 << 16), &found.file) == OK)
        found.line = (int)info.LineNumber;
    Line *slot;
    if (m && table_put(&s->lines, KEY_U(address), (void **)&slot) == OK)
        *slot = found;
    *file = found.file;
    *line = found.line;
    return name;
}

SleepyErr symbols_save_minidump(Symbols *s, SleepyStr *path)
{
    if (!s->is64)
        core_logf(SLEEPY_LOG_WARNING, "Warning: minidumps of 32-bit processes saved by 64-bit processes will most likely not "
                                    "be saved correctly.\nUse the 32-bit version of " APPNAME
                                    " to profile 32-bit processes if a minidump needs to be included.");
    Path dir;
    dir.len = (int)GetTempPathW(PATH_CAP, dir.chars);
    if (!dir.len || dir.len >= PATH_CAP || !GetTempFileNameW(path_cstr(&dir), L"slp", 0, s->minidump.chars))
        return core_fail_win32(STR(L"GetTempFileName"));
    s->minidump.len = str_from_win32(s->minidump.chars, PATH_CAP).len;
    HANDLE f = CreateFileW(path_cstr(&s->minidump), GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    SleepyErr e = SLEEPY_OK;
    if (f == INVALID_HANDLE_VALUE)
        e = core_fail_win32(STR(L"CreateFile"));
    else if (!s->dbghelp->MiniDumpWriteDump(s->process, GetProcessId(s->process), f, MiniDumpNormal, NULL, NULL, NULL))
        e = core_fail_win32(STR(L"MiniDumpWriteDump"));
    if (f != INVALID_HANDLE_VALUE)
        CloseHandle(f);
    if (e != SLEEPY_OK) {
        DeleteFileW(path_cstr(&s->minidump));
        return e;
    }
    *path = path_str(&s->minidump);
    return SLEEPY_OK;
}

SleepyErr sleepy_download_symbols(unsigned pid, SleepyProgressFn progress, void *ctx)
{
    Progress p = { progress, ctx };
    if (progress)
        atomic_store(&download, &p);
    Symbols *s;
    SleepyErr e = symbols_load(pid, true, &s);
    atomic_store(&download, NULL);
    if (e != SLEEPY_OK)
        return e;
    symbols_free(s);
    if (progress)
        progress(ctx, STR(L""), -1, 0);
    return SLEEPY_OK;
}