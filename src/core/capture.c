// The capture model: a .sleepy file (a zip of text entries) read into a Model, the queries over
// it, and the view state: root, thread filter, name filters, collapsing OS code.
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <dbgeng.h>
#include <dbghelp.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
#include "capture.h"
#include "appinfo.h"

enum { PROGRESS_MAX = 0x8000 };   // a progress bar's range is 16 bits

#define MODEL_RESERVE ((size_t)16 << 30)
#define SCRATCH_RESERVE ((size_t)16 << 30)
#define RESULT_RESERVE ((size_t)4 << 30)
#define VIEW_RESERVE ((size_t)64 << 20)

static bool is_space(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == L'\v' || c == L'\f';
}

// ---- OS functions and modules ------------------------------------------------------------

static INIT_ONCE os_once = INIT_ONCE_STATIC_INIT;
static SRWLOCK os_lock = SRWLOCK_INIT;
static Arena os_arena;
static Table os_functions;   // as written
static Table os_modules;     // in lower case (ASCII), as they compare

static void defer_unlock_shared(SRWLOCK **l) { if (*l) ReleaseSRWLockShared(*l); }
static void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }

// The key a name has in its list; empty when it is too long to be in one.
static Str os_key(Str name, bool lower, Buf *b)
{
    if (!lower)
        return name;
    buf_clear(b);
    for (int i = 0; i < name.len; i++)
        buf_putc(b, name.chars[i] >= L'A' && name.chars[i] <= L'Z' ? name.chars[i] + (L'a' - L'A') : name.chars[i]);
    return b->over ? (Str){ 0, L"" } : buf_str(b);
}

// One name per line; the file is in the working directory, or beside the program or above it.
static void os_list_load(Str name, Table *set, bool lower)
{
    Path path;
    HANDLE f DEFER(defer_close_handle) = INVALID_HANDLE_VALUE;
    if (path_set(&path, name) == OK)
        f = CreateFileW(path_cstr(&path), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    Path exe;
    exe.len = (int)GetModuleFileNameW(NULL, exe.chars, PATH_CAP);
    for (int end = str_rfind_char(path_str(&exe), L'\\'); f == INVALID_HANDLE_VALUE && end > 0;
         end = str_rfind_char(str_sub(path_str(&exe), 0, end), L'\\')) {
        BUF(p, PATH_CAP);
        buf_put(&p, str_sub(path_str(&exe), 0, end));
        buf_putc(&p, L'\\');
        buf_put(&p, name);
        if (!p.over)
            f = CreateFileW(buf_cstr(&p), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    }
    LARGE_INTEGER size;
    if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &size) || size.QuadPart > (1 << 24))
        return;
    Arena tmp DEFER(defer_arena_release) = { 0 };
    int n = (int)size.QuadPart;
    if (arena_init(&tmp, (size_t)n * 3 + 4096) != OK)
        return;
    char *bytes = ARENA_NEW(&tmp, char, n + 1);
    wchar_t *text = ARENA_NEW(&tmp, wchar_t, n + 1);
    DWORD got = 0;
    if (!bytes || !text || !ReadFile(f, bytes, (DWORD)n, &got, NULL))
        return;
    Str all = { got ? MultiByteToWideChar(CP_UTF8, 0, bytes, (int)got, text, n) : 0, text };
    Buf key;
    if (buf_in_arena(&tmp, 1024, &key) != OK)
        return;
    for (int at = 0; at < all.len;) {
        int end = at;
        while (end < all.len && all.chars[end] != L'\n')
            end++;
        Str line = str_sub(all, at, end - at);
        at = end + 1;
        while (line.len && is_space(line.chars[0]))
            line = str_sub(line, 1, -1);
        while (line.len && is_space(line.chars[line.len - 1]))
            line.len--;
        Str k = os_key(line, lower, &key);
        if (k.len && set_add(set, KEY_S(k)) != OK)
            return;
    }
}

static BOOL CALLBACK os_lists_init(INIT_ONCE *once, void *param, void **ctx)
{
    (void)once, (void)param, (void)ctx;
    if (arena_init(&os_arena, (size_t)64 << 20) != OK)
        return TRUE;   // empty lists: nothing collapses
    set_init(&os_functions, &os_arena, KEY_STR);
    set_init(&os_modules, &os_arena, KEY_STR);
    os_list_load(STR(L"osfunctions.txt"), &os_functions, false);
    os_list_load(STR(L"osmodules.txt"), &os_modules, true);
    return TRUE;
}

static bool os_has(Table *set, Str name, bool lower)
{
    InitOnceExecuteOnce(&os_once, os_lists_init, NULL, NULL);
    BUF(key, 1024);
    Str k = os_key(name, lower, &key);
    SRWLOCK *held DEFER(defer_unlock_shared) = &os_lock;
    AcquireSRWLockShared(held);
    return k.len && table_has(set, KEY_S(k));
}

static SleepyErr os_change(Table *set, Str name, bool lower, bool add)
{
    InitOnceExecuteOnce(&os_once, os_lists_init, NULL, NULL);
    BUF(key, 1024);
    Str k = os_key(name, lower, &key);
    if (!k.len)
        return core_fail(SLEEPY_ERR_INVALID, "Invalid name");
    SRWLOCK *held DEFER(defer_unlock) = &os_lock;
    AcquireSRWLockExclusive(held);
    if (!add)
        table_remove(set, KEY_S(k));
    else if (set_add(set, KEY_S(k)) != OK)
        return core_fail_memory();
    return SLEEPY_OK;
}

bool sleepy_is_os_function(SleepyStr name)
{
    return check_str(name) == SLEEPY_OK && os_has(&os_functions, name, false);
}

bool sleepy_is_os_module(SleepyStr name)
{
    return check_str(name) == SLEEPY_OK && os_has(&os_modules, name, true);
}

// ---- The minidump: names the capture lacked, looked up with dbgeng ----------------------

static HRESULT STDMETHODCALLTYPE dump_out_query(IDebugOutputCallbacksWide *self, REFIID iid, PVOID *out)
{
    (void)self, (void)iid;
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dump_out_ref(IDebugOutputCallbacksWide *self)
{
    (void)self;
    return 1;
}

static HRESULT STDMETHODCALLTYPE dump_out_text(IDebugOutputCallbacksWide *self, ULONG mask, PCWSTR text)
{
    (void)self, (void)mask;
    core_log(CORE_LOG_INFO, L"%ls", text);
    return S_OK;
}

static IDebugOutputCallbacksWideVtbl dump_out_vtbl = { dump_out_query, dump_out_ref, dump_out_ref, dump_out_text };
static IDebugOutputCallbacksWide dump_out = { &dump_out_vtbl };

static void dump_close(Minidump *d)
{
    if (d->client) {
        d->client->lpVtbl->EndSession(d->client, DEBUG_END_ACTIVE_TERMINATE);
        d->client->lpVtbl->Release(d->client);
    }
    if (d->control)
        d->control->lpVtbl->Release(d->control);
    if (d->symbols)
        d->symbols->lpVtbl->Release(d->symbols);
    if (d->file.len)
        DeleteFileW(path_cstr(&d->file));
    *d = (Minidump){ 0 };
}

// Opens the dump in file, which is deleted at close (also when this fails, which it logs).
static void dump_open(Minidump *d, Str file)
{
    *d = (Minidump){ 0 };
    (void)path_set(&d->file, file);   // it came from GetTempFileName
    SleepySettings s;
    sleepy_get_settings(&s);
    BUF(sympath, 4096);
    buf_put(&sympath, s.symbol_search_path);
    if (s.use_symbol_server) {
        if (sympath.len)
            buf_putc(&sympath, L';');
        buf_printf(&sympath, "SRV*%.*ls*%.*ls", STR_ARG(s.symbol_cache_dir), STR_ARG(s.symbol_server));
    }

    IDebugClient *client = NULL;
    const char *step = "DebugCreate";
    HRESULT hr = DebugCreate(&IID_IDebugClient, (void **)&client);
    if (hr == S_OK) {
        step = "QueryInterface(IDebugClient5)";
        hr = client->lpVtbl->QueryInterface(client, &IID_IDebugClient5, (void **)&d->client);
    }
    if (hr == S_OK) {
        step = "QueryInterface(IDebugControl4)";
        hr = client->lpVtbl->QueryInterface(client, &IID_IDebugControl4, (void **)&d->control);
    }
    if (hr == S_OK) {
        step = "QueryInterface(IDebugSymbols3)";
        hr = client->lpVtbl->QueryInterface(client, &IID_IDebugSymbols3, (void **)&d->symbols);
    }
    if (client)
        client->lpVtbl->Release(client);
    if (hr == S_OK) {
        step = "IDebugClient5::SetOutputCallbacksWide";
        hr = d->client->lpVtbl->SetOutputCallbacksWide(d->client, &dump_out);
    }
    if (hr == S_OK) {
        step = "IDebugSymbols::SetSymbolOptions";
        hr = d->symbols->lpVtbl->SetSymbolOptions(d->symbols, SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_OMAP_FIND_NEAREST |
                                                                  SYMOPT_AUTO_PUBLICS | SYMOPT_DEBUG);
    }
    if (hr == S_OK) {
        step = "IDebugSymbols::SetSymbolPathWide";
        hr = d->symbols->lpVtbl->SetSymbolPathWide(d->symbols, buf_cstr(&sympath));
    }
    if (hr == S_OK) {
        step = "IDebugClient5::OpenDumpFileWide";
        hr = d->client->lpVtbl->OpenDumpFileWide(d->client, path_cstr(&d->file), 0);
    }
    if (hr == S_OK) {
        step = "IDebugControl::WaitForEvent";
        hr = d->control->lpVtbl->WaitForEvent(d->control, 0, INFINITE);
    }
    if (hr == S_OK)
        return;
    BUF(sys, 512);
    buf_wrote(&sys, (int)FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)hr,
                                        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buf_room(&sys),
                                        (DWORD)buf_room_len(&sys), NULL));
    Str text = str_trim(buf_str(&sys));
    core_logf(CORE_LOG_ERROR, "%s: %.*ls (error 0x%08lx)\n", step, STR_ARG(text), (unsigned long)hr);
    dump_close(d);
}

// Replaces what the dump knows: the module, the name (without "module!"), the file and line.
// New strings go in a.
static Err dump_lookup(Minidump *d, unsigned long long address, Arena *a, Str *module, Str *name, Str *file,
                       unsigned *line)
{
    if (!d->symbols)
        return OK;
    IDebugSymbols3 *s = d->symbols;
    BUF(text, 4096);
    ULONG index;
    if (SUCCEEDED(s->lpVtbl->GetModuleByOffset(s, address, 0, &index, NULL)) &&
        SUCCEEDED(s->lpVtbl->GetModuleNameStringWide(s, DEBUG_MODNAME_MODULE, index, 0, text.chars, (ULONG)text.cap, NULL)) &&
        str_copy(a, str_from_win32(text.chars, text.cap), module) != OK)
        return ERR_FULL;
    if (SUCCEEDED(s->lpVtbl->GetNameByOffsetWide(s, address, text.chars, (ULONG)text.cap, NULL, NULL))) {
        Str found = str_from_win32(text.chars, text.cap);
        if (!str_eq(found, *module)) {
            if (found.len > module->len + 1 && str_starts(found, *module) && found.chars[module->len] == L'!')
                found = str_sub(found, module->len + 1, -1);
            if (str_copy(a, found, name) != OK)
                return ERR_FULL;
        }
    }
    ULONG found_line;
    if (SUCCEEDED(s->lpVtbl->GetLineByOffsetWide(s, address, &found_line, text.chars, (ULONG)text.cap, NULL, NULL))) {
        if (str_copy(a, str_from_win32(text.chars, text.cap), file) != OK)
            return ERR_FULL;
        *line = found_line;
    }
    return OK;
}

// ---- Reading the file --------------------------------------------------------------------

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

static size_t zip_write(void *opaque, mz_uint64 offset, const void *buf, size_t n)
{
    OVERLAPPED o = { .Offset = (DWORD)offset, .OffsetHigh = (DWORD)(offset >> 32) };
    DWORD wrote = 0;
    return WriteFile(opaque, buf, (DWORD)n, &wrote, &o) ? wrote : 0;
}

static void defer_zip_end(mz_zip_archive *z) { mz_zip_reader_end(z); }

// An entry's UTF-8 text as UTF-16, in a.
static SleepyErr zip_text(mz_zip_archive *zip, const char *name, Str missing, Arena *a, Str *out)
{
    int i = mz_zip_reader_locate_file(zip, name, NULL, 0);
    mz_zip_archive_file_stat st;
    if (i < 0 || !mz_zip_reader_file_stat(zip, (mz_uint)i, &st))
        return core_fail(SLEEPY_ERR_FAILED, "%.*ls", STR_ARG(missing));
    if (st.m_uncomp_size > 0x3FFFFFFF)
        return core_fail_memory();
    int size = (int)st.m_uncomp_size;
    wchar_t *text = ARENA_NEW(a, wchar_t, size + 1);
    size_t mark = arena_mark(a);
    char *bytes = ARENA_NEW(a, char, size + 1);
    if (!text || !bytes)
        return core_fail_memory();
    if (!mz_zip_reader_extract_to_mem(zip, (mz_uint)i, bytes, (size_t)size, 0))
        return core_fail(SLEEPY_ERR_FAILED, "%.*ls", STR_ARG(missing));
    *out = (Str){ size ? MultiByteToWideChar(CP_UTF8, 0, bytes, size, text, size) : 0, text };
    arena_reset(a, mark);
    return SLEEPY_OK;
}

// The next line from *at; \n, \r and \r\n each end one. false at the end of the text.
static bool next_line(Str text, int *at, Str *line)
{
    if (*at >= text.len)
        return false;
    int end = *at;
    while (end < text.len && text.chars[end] != L'\n' && text.chars[end] != L'\r')
        end++;
    *line = str_sub(text, *at, end - *at);
    *at = end;
    if (*at < text.len && text.chars[(*at)++] == L'\r' && *at < text.len && text.chars[*at] == L'\n')
        (*at)++;
    return true;
}

// The next word from *at, spaces skipped; empty at the end.
static Str next_word(Str s, int *at)
{
    int i = *at;
    while (i < s.len && is_space(s.chars[i]))
        i++;
    int start = i;
    while (i < s.len && !is_space(s.chars[i]))
        i++;
    *at = i;
    return str_sub(s, start, i - start);
}

// Exact (correctly rounded) when the digits fit in 53 bits and the power of ten is within 22,
// which holds for what the profiler writes (%g and %f).
bool parse_double(Str s, int *at, double *out)
{
    static const double pow10[] = { 1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                    1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    int i = *at;
    while (i < s.len && is_space(s.chars[i]))
        i++;
    bool negative = false;
    if (i < s.len && (s.chars[i] == L'-' || s.chars[i] == L'+'))
        negative = s.chars[i++] == L'-';
    unsigned long long digits = 0;
    int scale = 0;
    bool any = false;
    for (; i < s.len && s.chars[i] >= L'0' && s.chars[i] <= L'9'; i++, any = true) {
        if (digits < 100000000000000000ull)
            digits = digits * 10 + (unsigned)(s.chars[i] - L'0');
        else
            scale++;
    }
    if (i < s.len && s.chars[i] == L'.') {
        for (i++; i < s.len && s.chars[i] >= L'0' && s.chars[i] <= L'9'; i++, any = true) {
            if (digits < 100000000000000000ull) {
                digits = digits * 10 + (unsigned)(s.chars[i] - L'0');
                scale--;
            }
        }
    }
    if (!any)
        return false;
    if (i < s.len && (s.chars[i] == L'e' || s.chars[i] == L'E')) {
        int j = i + 1, sign = 1, e = 0;
        if (j < s.len && (s.chars[j] == L'-' || s.chars[j] == L'+'))
            sign = s.chars[j++] == L'-' ? -1 : 1;
        if (j < s.len && s.chars[j] >= L'0' && s.chars[j] <= L'9') {
            for (; j < s.len && s.chars[j] >= L'0' && s.chars[j] <= L'9'; j++)
                if (e < 10000)
                    e = e * 10 + (s.chars[j] - L'0');
            scale += sign * e;
            i = j;
        }
    }
    double v = (double)digits;
    for (; scale > 22; scale -= 22)
        v *= 1e22;
    for (; scale < -22; scale += 22)
        v /= 1e22;
    v = scale < 0 ? v / pow10[-scale] : v * pow10[scale];
    *out = negative ? -v : v;
    *at = i;
    return true;
}

// A quoted string from *at, where \ escapes the next character; unescaped into a.
static SleepyErr read_quoted(Str line, int *at, Arena *a, Str *out)
{
    int i = *at;
    for (; i < line.len && line.chars[i] != L'"'; i++)
        if (!is_space(line.chars[i]))
            return core_fail(SLEEPY_ERR_FAILED, "Expected quoted string, got %lc", (wint_t)line.chars[i]);
    if (i == line.len)
        return core_fail(SLEEPY_ERR_FAILED, "Expected quoted string, got end of stream");
    i++;
    int n = 0, end = i;
    for (; end < line.len && line.chars[end] != L'"'; end++, n++)
        if (line.chars[end] == L'\\')
            end++;
    if (end >= line.len)
        return core_fail(SLEEPY_ERR_FAILED, "Unexpected end of stream while reading quoted string");
    wchar_t *p = ARENA_NEW(a, wchar_t, n + 1);
    if (!p)
        return core_fail_memory();
    for (int k = 0; i < end; i++) {
        if (line.chars[i] == L'\\')
            i++;
        p[k++] = line.chars[i];
    }
    *out = (Str){ n, p };
    *at = end + 1;
    return SLEEPY_OK;
}

// Symbols.txt, a line per address: 0xaddress "module" "name" "file" line. Addresses of one
// function (same module, file and name) share a Symbol.
static SleepyErr load_symbols(SleepyCapture *c, Model *m, Str text, Progress p)
{
    Arena *s = &c->scratch;
    Table keys, files, modules;   // to the index in m
    table_init(&keys, s, KEY_STR, sizeof(int));
    table_init(&files, s, KEY_STR, sizeof(int));
    table_init(&modules, s, KEY_STR, sizeof(int));
    if (!progress_report(p, STR(L"Loading symbols..."), 0, PROGRESS_MAX))
        return core_fail_cancelled();
    InitOnceExecuteOnce(&os_once, os_lists_init, NULL, NULL);
    SRWLOCK *held DEFER(defer_unlock_shared) = &os_lock;
    AcquireSRWLockShared(held);
    BUF(lower, 1024);
    bool warned = false;
    Str line;
    for (int at = 0; next_line(text, &at, &line) && line.len;) {
        int i = 0;
        unsigned long long address;
        if (str_to_u64(next_word(line, &i), 16, &address) != OK)
            return core_fail(SLEEPY_ERR_FAILED, "Malformed capture: a symbol has no address: %.*ls", STR_ARG(line));
        Str module, name, file;
        SleepyErr e = read_quoted(line, &i, s, &module);
        if (e == SLEEPY_OK)
            e = read_quoted(line, &i, s, &name);
        if (e == SLEEPY_OK)
            e = read_quoted(line, &i, s, &file);
        if (e != SLEEPY_OK)
            return e;
        unsigned source_line = 0;
        Str number = next_word(line, &i);
        if (number.len) {
            bool minus = number.chars[0] == L'-';
            unsigned long long v;
            if (str_to_u64(str_sub(number, minus, -1), 10, &v) != OK)
                return core_fail(SLEEPY_ERR_FAILED, "Trailing data in line: %.*ls", STR_ARG(line));
            source_line = minus ? 0u - (unsigned)v : (unsigned)v;
        }
        if (next_word(line, &i).len)
            return core_fail(SLEEPY_ERR_FAILED, "Trailing data in line: %.*ls", STR_ARG(line));

        int before = m->addrs.count;
        AddrInfo *info;
        if (table_put(&m->addrs, KEY_U(address), (void **)&info) != OK)
            return core_fail_memory();
        if (m->addrs.count == before) {
            if (!warned)
                core_logf(CORE_LOG_WARNING, "Duplicate address in symbol list:\nAddress: %#llx\nSymbol: %.*ls", address,
                          STR_ARG(name));
            warned = true;
            continue;
        }
        if (dump_lookup(&c->dump, address, s, &module, &name, &file, &source_line) != OK)
            return core_fail_memory();
        info->line = source_line;

        int *id;
        int file_id, module_id;
        before = files.count;
        if (table_put(&files, KEY_S(file), (void **)&id) != OK)
            return core_fail_memory();
        if (files.count > before) {
            Str copy;
            *id = m->files.count;
            if (str_copy(&m->arena, file, &copy) != OK || array_push(&m->files, copy) != OK)
                return core_fail_memory();
        }
        file_id = *id;
        before = modules.count;
        if (table_put(&modules, KEY_S(module), (void **)&id) != OK)
            return core_fail_memory();
        if (modules.count > before) {
            Str copy;
            *id = m->modules.count;
            if (str_copy(&m->arena, module, &copy) != OK || array_push(&m->modules, copy) != OK)
                return core_fail_memory();
        }
        module_id = *id;

        Buf key;
        if (buf_in_arena(s, module.len + file.len + name.len + 3, &key) != OK)
            return core_fail_memory();
        buf_put(&key, module);
        buf_putc(&key, L'/');
        buf_put(&key, file);
        buf_putc(&key, L'/');
        buf_put(&key, name);
        before = keys.count;
        if (table_put(&keys, KEY_S(buf_str(&key)), (void **)&id) != OK)
            return core_fail_memory();
        if (keys.count > before) {
            Symbol sym = {
                .address = address,
                .file = file_id,
                .module = module_id,
                .collapse_function = table_has(&os_functions, KEY_S(name)),
            };
            Str k = os_key(module, true, &lower);
            sym.collapse_module = k.len && table_has(&os_modules, KEY_S(k));
            *id = m->symbols.count;
            if (str_copy(&m->arena, name, &sym.name) != OK || array_push(&m->symbols, sym) != OK ||
                array_push(&m->names, sym.name) != OK)
                return core_fail_memory();
        }
        info->symbol = *id;

        if (at < text.len && !progress_report(p, STR(L""), (int)((long long)PROGRESS_MAX * at / text.len), PROGRESS_MAX))
            return core_fail_cancelled();
    }
    (void)progress_report(p, STR(L""), -1, PROGRESS_MAX);
    return SLEEPY_OK;
}

static int stack_order(void *ctx, int a, int b)
{
    const Stack *x = (const Stack *)ctx + a, *y = (const Stack *)ctx + b;
    if (x->depth != y->depth)
        return x->depth < y->depth ? -1 : 1;
    for (int i = 0; i < x->depth; i++)
        if (x->frames[i].address != y->frames[i].address)
            return x->frames[i].address < y->frames[i].address ? -1 : 1;
    return 0;
}

// Callstacks.txt, pairs of lines: the addresses (leaf first), then thread and sample count
// pairs. Collapsing drops what an OS function calls, and the OS modules a stack starts in but
// the outermost. Equal stacks merge, their counts added per thread.
static SleepyErr load_stacks(SleepyCapture *c, Model *m, Str text, bool collapse, Progress p)
{
    Arena *s = &c->scratch;
    ARRAY(Stack) raw;
    array_init(&raw, s);
    if (!progress_report(p, STR(L"Loading callstacks..."), 0, PROGRESS_MAX))
        return core_fail_cancelled();
    Str addresses, counts;
    for (int at = 0; next_line(text, &at, &addresses) && next_line(text, &at, &counts) && addresses.len && counts.len;) {
        int words = 0;
        for (int i = 0; next_word(addresses, &i).len;)
            words++;
        Frame *frames = ARENA_NEW(s, Frame, words + 1);
        if (!frames)
            return core_fail_memory();
        int depth = 0, read = 0;
        for (int i = 0;;) {
            unsigned long long address;
            if (str_to_u64(next_word(addresses, &i), 16, &address) != OK)
                break;
            const AddrInfo *info = table_get(&m->addrs, KEY_U(address));
            if (!info)
                return core_fail(SLEEPY_ERR_FAILED, "Malformed capture: a call stack uses an address that has no symbol.");
            if (collapse && m->symbols.items[info->symbol].collapse_function)
                depth = 0;
            frames[depth++] = (Frame){ address, info->symbol, info->line };
            read++;
        }
        if (!read)
            return core_fail(SLEEPY_ERR_FAILED, "Malformed capture: a call stack has no addresses.");

        words = 0;
        for (int i = 0; next_word(counts, &i).len;)
            words++;
        ThreadCount *threads = ARENA_NEW(s, ThreadCount, words / 2 + 1);
        if (!threads)
            return core_fail_memory();
        int thread_count = 0;
        for (int i = 0;;) {
            unsigned long long tid;
            double count;
            if (str_to_u64(next_word(counts, &i), 10, &tid) != OK || tid > 0xFFFFFFFFull || !parse_double(counts, &i, &count))
                break;
            int k = 0;
            while (k < thread_count && threads[k].tid < tid)
                k++;
            if (k < thread_count && threads[k].tid == tid)
                continue;   // the first count stands
            mem_move(threads + k + 1, threads + k, (size_t)(thread_count - k) * sizeof *threads);
            threads[k] = (ThreadCount){ (unsigned)tid, count };
            thread_count++;
        }

        int start = 0;
        if (collapse && depth >= 2 && m->symbols.items[frames[0].symbol].collapse_module)
            while (depth - start >= 2 && m->symbols.items[frames[start + 1].symbol].collapse_module)
                start++;
        if (array_push(&raw, ((Stack){ .depth = depth - start, .thread_count = thread_count, .frames = frames + start,
                                       .threads = threads })) != OK)
            return core_fail_memory();

        if (at < text.len && !progress_report(p, STR(L""), (int)((long long)PROGRESS_MAX * at / text.len), PROGRESS_MAX))
            return core_fail_cancelled();
    }

    if (!progress_report(p, STR(L"Sorting..."), 0, 0))
        return core_fail_cancelled();
    int n = raw.count;
    int *order = ARENA_NEW(s, int, n + 1);
    if (!order)
        return core_fail_memory();
    for (int i = 0; i < n; i++)
        order[i] = i;
    if (sort_ints(order, n, stack_order, raw.items, s) != OK)
        return core_fail_memory();

    if (!progress_report(p, STR(L"Filtering..."), 0, PROGRESS_MAX))
        return core_fail_cancelled();
    for (int k = 0, reported = 0; k < n;) {
        if (k - reported >= 256) {
            reported = k;
            if (!progress_report(p, STR(L""), (int)((long long)PROGRESS_MAX * k / n), PROGRESS_MAX))
                return core_fail_cancelled();
        }
        ARENA_SCOPE(group, s);
        const Stack *first = &raw.items[order[k]];
        ARRAY(ThreadCount) merged;
        array_init(&merged, s);
        if (array_reserve(&merged, first->thread_count + 1) != OK)
            return core_fail_memory();
        for (int t = 0; t < first->thread_count; t++)
            merged.items[merged.count++] = first->threads[t];
        int j = k + 1;
        for (; j < n && stack_order(raw.items, order[k], order[j]) == 0; j++) {
            const Stack *same = &raw.items[order[j]];
            for (int t = 0; t < same->thread_count; t++) {
                ThreadCount tc = same->threads[t];
                int at = 0;
                while (at < merged.count && merged.items[at].tid < tc.tid)
                    at++;
                if (at < merged.count && merged.items[at].tid == tc.tid) {
                    merged.items[at].count += tc.count;
                    continue;
                }
                if (array_push(&merged, tc) != OK)
                    return core_fail_memory();
                mem_move(merged.items + at + 1, merged.items + at, (size_t)(merged.count - 1 - at) * sizeof tc);
                merged.items[at] = tc;
            }
        }
        Frame *frames = ARENA_NEW(&m->arena, Frame, first->depth);
        ThreadCount *threads = ARENA_NEW(&m->arena, ThreadCount, merged.count + 1);
        if (!frames || !threads)
            return core_fail_memory();
        mem_copy(frames, first->frames, (size_t)first->depth * sizeof *frames);
        mem_copy(threads, merged.items, (size_t)merged.count * sizeof *threads);
        if (array_push(&m->stacks, ((Stack){ .depth = first->depth, .thread_count = merged.count, .frames = frames,
                                             .threads = threads })) != OK)
            return core_fail_memory();
        k = j;
    }
    (void)progress_report(p, STR(L""), -1, PROGRESS_MAX);
    return SLEEPY_OK;
}

// Threads.txt, pairs of lines: the thread id, then its name.
static SleepyErr load_threads(Model *m, Str text, Progress p)
{
    if (!progress_report(p, STR(L"Loading threads..."), 0, PROGRESS_MAX))
        return core_fail_cancelled();
    Str id, name;
    for (int at = 0; next_line(text, &at, &id) && next_line(text, &at, &name) && id.len && name.len;) {
        int i = 0;
        unsigned long long tid;
        if (str_to_u64(next_word(id, &i), 10, &tid) != OK)
            tid = 0;
        ThreadName t = { (unsigned)tid, { 0, L"" } };
        if (str_copy(&m->arena, name, &t.name) != OK)
            return core_fail_memory();
        int k = 0;
        while (k < m->threads.count && m->threads.items[k].tid < t.tid)
            k++;
        if (k < m->threads.count && m->threads.items[k].tid == t.tid) {
            m->threads.items[k] = t;   // the last name stands
        } else {
            if (array_push(&m->threads, t) != OK)
                return core_fail_memory();
            mem_move(m->threads.items + k + 1, m->threads.items + k, (size_t)(m->threads.count - 1 - k) * sizeof t);
            m->threads.items[k] = t;
        }
        if (at < text.len && !progress_report(p, STR(L""), (int)((long long)PROGRESS_MAX * at / text.len), PROGRESS_MAX))
            return core_fail_cancelled();
    }
    (void)progress_report(p, STR(L""), -1, PROGRESS_MAX);
    return SLEEPY_OK;
}

// Stats.txt: "Name: value" lines, kept as they are; the target and the duration are read.
static SleepyErr load_stats(Model *m, Str text)
{
    Str line;
    for (int at = 0; next_line(text, &at, &line) && line.len;) {
        Str copy;
        if (str_copy(&m->arena, line, &copy) != OK || array_push(&m->stats, copy) != OK)
            return core_fail_memory();
        int space = str_find_char(copy, L' ');
        Str value = space < 0 ? STR(L"") : str_sub(copy, space + 1, -1);
        int i = 0;
        double duration;
        if (str_starts(copy, STR(L"Filename:")))
            m->target = value;
        else if (str_starts(copy, STR(L"Duration:")) && parse_double(value, &i, &duration) && i == value.len)
            m->duration = duration;
    }
    return SLEEPY_OK;
}

static SleepyErr read_model(SleepyCapture *c, Model *m, bool collapse, bool extract_dump, Progress p)
{
    HANDLE f DEFER(defer_close_handle) = CreateFileW(path_cstr(&c->path), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                                     NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER size;
    if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &size))
        return core_fail(SLEEPY_ERR_FAILED, "Input stream error opening profile data.");
    mz_zip_archive zip DEFER(defer_zip_end) = { 0 };
    zip.m_pRead = zip_read;
    zip.m_pIO_opaque = f;
    if (!mz_zip_reader_init(&zip, (mz_uint64)size.QuadPart, 0))
        return core_fail(SLEEPY_ERR_FAILED, "ZIP error opening profile data.");

    // The entries' names; one says which version of the format the file needs.
    mz_uint entries = mz_zip_reader_get_num_files(&zip);
    Str *names = ARENA_NEW(&c->scratch, Str, entries + 1);
    if (!names)
        return core_fail_memory();
    bool version_found = false;
    for (mz_uint i = 0; i < entries; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st))
            return core_fail(SLEEPY_ERR_FAILED, "ZIP error opening profile data.");
        BUF(name, 1024);
        buf_wrote(&name, MultiByteToWideChar(CP_UTF8, 0, st.m_filename, -1, buf_room(&name), buf_room_len(&name)) - 1);
        if (str_copy(&c->scratch, buf_str(&name), &names[i]) != OK)
            return core_fail_memory();
        Str n = names[i];
        if (n.len >= 17 && str_starts(n, STR(L"Version ")) && str_ends(n, STR(L" required"))) {
            version_found = true;
            if (!str_eq(str_sub(n, 8, n.len - 17), STR(L"" FORMAT_VERSION)))
                return core_fail(SLEEPY_ERR_FAILED, "Cannot load capture file: %.*ls", STR_ARG(n));
        }
    }
    if (!version_found)
        return core_fail(SLEEPY_ERR_FAILED, "Unrecognized capture file");

    // The minidump first: the symbols are looked up in it.
    int dump = mz_zip_reader_locate_file(&zip, "minidump.dmp", NULL, 0);
    m->has_minidump = dump >= 0;
    if (dump >= 0 && extract_dump) {
        dump_close(&c->dump);
        Path dir, file;
        HANDLE out = INVALID_HANDLE_VALUE;
        dir.len = (int)GetTempPathW(PATH_CAP, dir.chars);
        if (dir.len > 0 && dir.len < PATH_CAP && GetTempFileNameW(path_cstr(&dir), L"sl", 0, file.chars)) {
            file.len = str_from_win32(file.chars, PATH_CAP).len;
            out = CreateFileW(path_cstr(&file), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        }
        bool extracted = out != INVALID_HANDLE_VALUE && mz_zip_reader_extract_to_callback(&zip, (mz_uint)dump, zip_write, out, 0);
        if (out != INVALID_HANDLE_VALUE)
            CloseHandle(out);
        if (extracted)
            dump_open(&c->dump, path_str(&file));
        else if (out != INVALID_HANDLE_VALUE)
            DeleteFileW(path_cstr(&file));
    }

    Str text;
    SleepyErr e;
    {
        ARENA_SCOPE(scope, &c->scratch);
        e = zip_text(&zip, "Symbols.txt", STR(L".sleepy file is missing symbol data"), &c->scratch, &text);
        if (e == SLEEPY_OK)
            e = load_symbols(c, m, text, p);
        if (e != SLEEPY_OK)
            return e;
    }
    {
        ARENA_SCOPE(scope, &c->scratch);
        e = zip_text(&zip, "Callstacks.txt", STR(L".sleepy file is missing callstack data"), &c->scratch, &text);
        if (e == SLEEPY_OK)
            e = load_stacks(c, m, text, collapse, p);
        if (e != SLEEPY_OK)
            return e;
    }
    {
        ARENA_SCOPE(scope, &c->scratch);
        e = zip_text(&zip, "Threads.txt", STR(L".sleepy file is missing thread data"), &c->scratch, &text);
        if (e == SLEEPY_OK)
            e = load_threads(m, text, p);
        if (e != SLEEPY_OK)
            return e;
    }
    {
        ARENA_SCOPE(scope, &c->scratch);
        e = zip_text(&zip, "Stats.txt", STR(L".sleepy file is missing capture metadata"), &c->scratch, &text);
        if (e == SLEEPY_OK)
            e = load_stats(m, text);
        if (e != SLEEPY_OK)
            return e;
    }

    for (mz_uint i = 0; i < entries; i++) {
        Str n = names[i];
        if (!str_eq(n, STR(L"Symbols.txt")) && !str_eq(n, STR(L"Callstacks.txt")) && !str_eq(n, STR(L"Threads.txt")) &&
            !str_eq(n, STR(L"Stats.txt")) && !str_eq(n, STR(L"minidump.dmp")) && !str_starts(n, STR(L"Version ")))
            core_logf(CORE_LOG_WARNING, "Other fluff found in capture file (%.*ls)\n", STR_ARG(n));
    }
    return SLEEPY_OK;
}

// ---- The view --------------------------------------------------------------------------------

// A stack's samples in the selected threads, added in the order of their ids.
static double stack_weight(const SleepyCapture *c, const Stack *s)
{
    double w = 0;
    if (!c->thread_filter.count) {
        for (int i = 0; i < s->thread_count; i++)
            w += s->threads[i].count;
        return w;
    }
    for (int i = 0, j = 0; i < c->thread_filter.count; i++) {
        unsigned tid = c->thread_filter.items[i];
        while (j < s->thread_count && s->threads[j].tid < tid)
            j++;
        if (j < s->thread_count && s->threads[j].tid == tid)
            w += s->threads[j].count;
    }
    return w;
}

static void apply_filters(SleepyCapture *c, Model *m)
{
    for (int i = 0; i < m->symbols.count; i++) {
        Symbol *s = &m->symbols.items[i];
        s->filtered = (c->filter_name.len && str_find(s->name, c->filter_name) < 0) ||
                      (c->filter_module.len && str_find(m->modules.items[s->module], c->filter_module) < 0) ||
                      (c->filter_file.len && str_find(m->files.items[s->file], c->filter_file) < 0);
    }
}

// The stacks in the view (they have the root and samples in the selected threads) and the
// function list: exclusive at the leaf, inclusive once per stack up to the root.
static SleepyErr scan(SleepyCapture *c, Model *m, int root, Progress p)
{
    if (!progress_report(p, STR(L"Scanning profile database..."), 0, m->stacks.count))
        return core_fail_cancelled();
    ARENA_SCOPE(scope, &c->scratch);
    bool *seen = ARENA_NEW(&c->scratch, bool, m->symbols.count + 1);
    if (!seen)
        return core_fail_memory();
    for (int i = 0; i < m->symbols.count; i++)
        m->symbols.items[i].exclusive = m->symbols.items[i].inclusive = 0;
    m->total = 0;
    int done = 0;
    for (int i = 0; i < m->stacks.count; i++) {
        Stack *s = &m->stacks.items[i];
        s->weight = stack_weight(c, s);
        bool has_root = root < 0;
        for (int f = 0; f < s->depth && !has_root; f++)
            has_root = s->frames[f].symbol == root;
        s->included = has_root && (!c->thread_filter.count || s->weight != 0);
        if (!s->included)
            continue;
        m->symbols.items[s->frames[0].symbol].exclusive += s->weight;
        for (int f = 0; f < s->depth; f++) {
            int id = s->frames[f].symbol;
            if (!seen[id]) {
                m->symbols.items[id].inclusive += s->weight;
                seen[id] = true;
            }
            if (id == root)
                break;
        }
        for (int f = 0; f < s->depth; f++)
            seen[s->frames[f].symbol] = false;
        m->total += s->weight;
        if (!progress_report(p, STR(L""), done++, m->stacks.count))
            return core_fail_cancelled();
    }
    (void)progress_report(p, STR(L""), -1, m->stacks.count);
    return SLEEPY_OK;
}

static void model_free(Model *m)
{
    if (!m)
        return;
    Arena a = m->arena;
    arena_release(&a);
}

// Reads the file into a new model, with the view of the current one: the root (by address),
// the thread filter and the name filters.
static SleepyErr load_model(SleepyCapture *c, bool collapse, bool extract_dump, Progress p, Model **out, int *root)
{
    Arena a;
    if (arena_init(&a, MODEL_RESERVE) != OK)
        return core_fail_memory();
    Model *m = ARENA_NEW(&a, Model, 1);
    m->arena = a;
    array_init(&m->symbols, &m->arena);
    array_init(&m->names, &m->arena);
    array_init(&m->files, &m->arena);
    array_init(&m->modules, &m->arena);
    table_init(&m->addrs, &m->arena, KEY_U64, sizeof(AddrInfo));
    array_init(&m->stacks, &m->arena);
    array_init(&m->threads, &m->arena);
    array_init(&m->stats, &m->arena);
    m->target = STR(L"");

    ARENA_SCOPE(scope, &c->scratch);
    SleepyErr e = read_model(c, m, collapse, extract_dump, p);
    int r = -1;
    if (e == SLEEPY_OK && c->root >= 0) {
        const AddrInfo *info = table_get(&m->addrs, KEY_U(c->model->symbols.items[c->root].address));
        if (info)
            r = info->symbol;
    }
    if (e == SLEEPY_OK) {
        apply_filters(c, m);
        e = scan(c, m, r, p);
    }
    if (e != SLEEPY_OK) {
        model_free(m);
        return e;
    }
    *out = m;
    *root = r;
    return SLEEPY_OK;
}

static SleepyErr reload(SleepyCapture *c, bool collapse, bool extract_dump, Progress p)
{
    Model *m;
    int root;
    SleepyErr e = load_model(c, collapse, extract_dump, p, &m, &root);
    if (e != SLEEPY_OK)
        return e;
    model_free(c->model);
    c->model = m;
    c->root = root;
    c->collapse_os = collapse;
    return SLEEPY_OK;
}

// ---- Opening and closing ---------------------------------------------------------------

static Arena *capture_arenas(SleepyCapture *c, int i)
{
    Arena *all[] = { &c->filter_arena,    &c->thread_arena,  &c->scratch,       &c->functions_arena, &c->callers_arena,
                     &c->callees_arena,   &c->stacks_arena,  &c->threads_arena, &c->samples_arena,   &c->lines_arena };
    return i < COUNTOF(all) ? all[i] : NULL;
}

SleepyErr sleepy_capture_open(SleepyStr path, bool collapse_os, SleepyProgressFn progress, void *ctx, SleepyCapture **out)
{
    SleepyErr e = check_str(path);
    if (e != SLEEPY_OK)
        return e;
    Arena self;
    if (arena_init(&self, (size_t)1 << 20) != OK)
        return core_fail_memory();
    SleepyCapture *c = ARENA_NEW(&self, SleepyCapture, 1);
    c->self = self;
    c->root = -1;
    c->filter_name = c->filter_module = c->filter_file = STR(L"");
    if (path_set(&c->path, path) != OK) {
        sleepy_capture_close(c);
        return core_fail(SLEEPY_ERR_INVALID, "The path is too long");
    }
    for (int i = 0; capture_arenas(c, i); i++) {
        size_t reserve = i < 2 ? VIEW_RESERVE : i == 2 ? SCRATCH_RESERVE : RESULT_RESERVE;
        if (arena_init(capture_arenas(c, i), reserve) != OK) {
            sleepy_capture_close(c);
            return core_fail_memory();
        }
    }
    array_init(&c->thread_filter, &c->thread_arena);
    Model *m;
    int root;
    e = load_model(c, collapse_os, false, (Progress){ progress, ctx }, &m, &root);
    if (e != SLEEPY_OK) {
        sleepy_capture_close(c);
        return e;
    }
    c->model = m;
    c->root = root;
    c->collapse_os = collapse_os;
    *out = c;
    return SLEEPY_OK;
}

void sleepy_capture_close(SleepyCapture *c)
{
    if (!c)
        return;
    dump_close(&c->dump);
    model_free(c->model);
    for (int i = 0; capture_arenas(c, i); i++)
        arena_release(capture_arenas(c, i));
    if (c->own_file)
        DeleteFileW(path_cstr(&c->path));
    Arena self = c->self;
    arena_release(&self);
}

void capture_own_file(SleepyCapture *c)
{
    c->own_file = true;
}

SleepyErr sleepy_capture_save_as(SleepyCapture *c, SleepyStr path)
{
    SleepyErr e = check_str(path);
    if (e != SLEEPY_OK)
        return e;
    Path to;
    if (path_set(&to, path) != OK)
        return core_fail(SLEEPY_ERR_INVALID, "The path is too long");
    if (!CopyFileW(path_cstr(&c->path), path_cstr(&to), FALSE))
        return core_fail_win32(STR(L"Could not save profile data"));
    return SLEEPY_OK;
}

SleepyErr sleepy_capture_load_minidump(SleepyCapture *c, SleepyProgressFn progress, void *ctx)
{
    return reload(c, c->collapse_os, true, (Progress){ progress, ctx });
}

// ---- Queries -----------------------------------------------------------------------------

static SleepyErr symbol_at(const SleepyCapture *c, unsigned long long address, int *symbol)
{
    const AddrInfo *info = table_get(&c->model->addrs, KEY_U(address));
    if (!info)
        return core_fail(SLEEPY_ERR_NOT_FOUND, "No such function");
    *symbol = info->symbol;
    return SLEEPY_OK;
}

unsigned line_at(const Model *m, unsigned long long address)
{
    const AddrInfo *info = table_get(&m->addrs, KEY_U(address));
    return info ? info->line : 0;
}

// A row of a function list: a function, or a call site for callers.
typedef struct Item {
    unsigned long long address;
    int symbol;
    unsigned line;
    double exclusive, inclusive;
} Item;

typedef ARRAY(Item) Items;

static SleepyFunction make_function(const Model *m, const Item *item, double total)
{
    const Symbol *s = &m->symbols.items[item->symbol];
    return (SleepyFunction){
        .address = item->address,
        .function_address = s->address,
        .id = (unsigned long long)item->symbol,
        .name = s->name,
        .module = m->modules.items[s->module],
        .source_file = m->files.items[s->file],
        .source_line = item->line,
        .exclusive = item->exclusive,
        .inclusive = item->inclusive,
        .exclusive_pct = total > 0 ? item->exclusive * 100.0 / total : 0.0,
        .inclusive_pct = total > 0 ? item->inclusive * 100.0 / total : 0.0,
        .collapsed = s->collapse_function || s->collapse_module,
    };
}

typedef struct ItemOrder {
    const Model *m;
    const Item *items;
    SleepySort sort;
    bool ascending;
} ItemOrder;

static int cmp_double(double a, double b) { return a < b ? -1 : a > b; }

// The list columns' order; ties by address, so equal rows never swap.
static int item_order(void *ctx, int ia, int ib)
{
    const ItemOrder *o = ctx;
    const Item *a = &o->items[o->ascending ? ia : ib], *b = &o->items[o->ascending ? ib : ia];
    const Symbol *sa = &o->m->symbols.items[a->symbol], *sb = &o->m->symbols.items[b->symbol];
    int r = 0;
    switch (o->sort) {
    case SLEEPY_SORT_NAME:
        r = str_cmp(sa->name, sb->name);
        break;
    case SLEEPY_SORT_EXCLUSIVE:
        r = a->exclusive != b->exclusive ? cmp_double(a->exclusive, b->exclusive) : cmp_double(a->inclusive, b->inclusive);
        break;
    case SLEEPY_SORT_INCLUSIVE:
        r = a->inclusive != b->inclusive ? cmp_double(a->inclusive, b->inclusive) : cmp_double(a->exclusive, b->exclusive);
        break;
    case SLEEPY_SORT_MODULE:
        r = str_cmp(o->m->modules.items[sa->module], o->m->modules.items[sb->module]);
        break;
    case SLEEPY_SORT_SOURCE_FILE:
        r = str_cmp(o->m->files.items[sa->file], o->m->files.items[sb->file]);
        break;
    case SLEEPY_SORT_SOURCE_LINE:
        r = a->line < b->line ? -1 : a->line > b->line;
        break;
    case SLEEPY_SORT_ADDRESS:
        break;
    }
    return r ? r : a->address < b->address ? -1 : a->address > b->address;
}

// The rows for items (in the scratch arena), sorted, into a.
static SleepyErr fill_functions(SleepyCapture *c, Arena *a, const Item *items, int n, double total, SleepySort sort,
                                bool ascending, SleepyFunctions *out)
{
    int *order = ARENA_NEW(&c->scratch, int, n + 1);
    if (!order)
        return core_fail_memory();
    for (int i = 0; i < n; i++)
        order[i] = i;
    ItemOrder o = { c->model, items, sort, ascending };
    if (sort_ints(order, n, item_order, &o, &c->scratch) != OK)
        return core_fail_memory();
    arena_reset(a, 0);
    SleepyFunction *rows = ARENA_NEW(a, SleepyFunction, n + 1);
    if (!rows)
        return core_fail_memory();
    for (int i = 0; i < n; i++)
        rows[i] = make_function(c->model, &items[order[i]], total);
    *out = (SleepyFunctions){ .count = n, .items = rows, .total = total };
    return SLEEPY_OK;
}

SleepyErr sleepy_capture_functions(SleepyCapture *c, SleepySort sort, bool ascending, SleepyFunctions *out)
{
    const Model *m = c->model;
    ARENA_SCOPE(scope, &c->scratch);
    Item *items = ARENA_NEW(&c->scratch, Item, m->symbols.count + 1);
    if (!items)
        return core_fail_memory();
    int n = 0;
    for (int i = 0; i < m->symbols.count; i++) {
        const Symbol *s = &m->symbols.items[i];
        if (!s->filtered)
            items[n++] = (Item){ s->address, i, line_at(m, s->address), s->exclusive, s->inclusive };
    }
    return fill_functions(c, &c->functions_arena, items, n, m->total, sort, ascending, out);
}

SleepyErr sleepy_capture_function(SleepyCapture *c, unsigned long long address, SleepyFunction *out)
{
    int id;
    SleepyErr e = symbol_at(c, address, &id);
    if (e != SLEEPY_OK)
        return e;
    const Symbol *s = &c->model->symbols.items[id];
    Item item = { address, id, line_at(c->model, address), s->exclusive, s->inclusive };
    c->one = make_function(c->model, &item, c->model->total);
    *out = c->one;
    return SLEEPY_OK;
}

// Adds weight to the item keyed by key (an address or a symbol), made from fresh when new.
static Err count_item(Table *index, Items *items, unsigned long long key, Item fresh, double weight)
{
    int before = index->count;
    int *at;
    if (table_put(index, KEY_U(key), (void **)&at) != OK)
        return ERR_FULL;
    if (index->count > before) {
        *at = items->count;
        if (array_push(items, fresh) != OK)
            return ERR_FULL;
    }
    items->items[*at].exclusive += weight;
    items->items[*at].inclusive += weight;
    return OK;
}

SleepyErr sleepy_capture_callers(SleepyCapture *c, unsigned long long address, SleepySort sort, bool ascending,
                                 SleepyFunctions *out)
{
    int target;
    SleepyErr e = symbol_at(c, address, &target);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    ARENA_SCOPE(scope, &c->scratch);
    Table index;
    table_init(&index, &c->scratch, KEY_U64, sizeof(int));
    Items items;
    array_init(&items, &c->scratch);
    double total = 0;
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        for (int n = 0; n + 1 < s->depth; n++) {
            int id = s->frames[n].symbol;
            if (id == c->root)
                break;
            if (id == target) {
                const Frame *caller = &s->frames[n + 1];
                if (count_item(&index, &items, caller->address, (Item){ caller->address, caller->symbol, caller->line, 0, 0 },
                               s->weight) != OK)
                    return core_fail_memory();
                total += s->weight;
                break;   // once per stack, for recursion
            }
        }
    }
    return fill_functions(c, &c->callers_arena, items.items, items.count, total, sort, ascending, out);
}

SleepyErr sleepy_capture_callees(SleepyCapture *c, unsigned long long address, SleepySort sort, bool ascending,
                                 SleepyFunctions *out)
{
    int target;
    SleepyErr e = symbol_at(c, address, &target);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    ARENA_SCOPE(scope, &c->scratch);
    Table index;
    table_init(&index, &c->scratch, KEY_U64, sizeof(int));
    Items items;
    array_init(&items, &c->scratch);
    double total = 0;
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        for (int n = 1; n < s->depth; n++) {
            if (s->frames[n - 1].symbol == c->root)
                break;   // above the root is outside the view, also when the root is the leaf
            if (s->frames[n].symbol == target) {
                int callee = s->frames[n - 1].symbol;
                unsigned long long at = m->symbols.items[callee].address;
                if (count_item(&index, &items, (unsigned long long)callee, (Item){ at, callee, line_at(m, at), 0, 0 },
                               s->weight) != OK)
                    return core_fail_memory();
                total += s->weight;
                break;
            }
            if (s->frames[n].symbol == c->root)
                break;
        }
    }
    return fill_functions(c, &c->callees_arena, items.items, items.count, total, sort, ascending, out);
}

static int weight_order(void *ctx, int a, int b)
{
    const Stack *stacks = ctx;
    return stacks[a].weight > stacks[b].weight ? -1 : stacks[a].weight < stacks[b].weight;
}

SleepyErr sleepy_capture_callstacks(SleepyCapture *c, unsigned long long address, SleepyCallstacks *out)
{
    int target;
    SleepyErr e = symbol_at(c, address, &target);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    ARENA_SCOPE(scope, &c->scratch);
    int *found = ARENA_NEW(&c->scratch, int, m->stacks.count + 1);
    if (!found)
        return core_fail_memory();
    int n = 0;
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        for (int f = 0; s->included && f < s->depth; f++) {
            if (s->frames[f].symbol == target) {
                found[n++] = i;
                break;
            }
        }
    }
    if (sort_ints(found, n, weight_order, m->stacks.items, &c->scratch) != OK)
        return core_fail_memory();
    arena_reset(&c->stacks_arena, 0);
    SleepyCallstack *rows = ARENA_NEW(&c->stacks_arena, SleepyCallstack, n + 1);
    if (!rows)
        return core_fail_memory();
    for (int i = 0; i < n; i++) {
        const Stack *s = &m->stacks.items[found[i]];
        SleepyFrame *frames = ARENA_NEW(&c->stacks_arena, SleepyFrame, s->depth);
        if (!frames)
            return core_fail_memory();
        for (int f = 0; f < s->depth; f++) {
            const Symbol *sym = &m->symbols.items[s->frames[f].symbol];
            frames[f] = (SleepyFrame){
                .address = s->frames[f].address,
                .function_address = sym->address,
                .name = sym->name,
                .module = m->modules.items[sym->module],
                .source_file = m->files.items[sym->file],
                .source_line = s->frames[f].line,
                .collapsed = sym->collapse_function || sym->collapse_module,
            };
        }
        rows[i] = (SleepyCallstack){
            .samples = s->weight,
            .percent = m->total > 0 ? s->weight * 100.0 / m->total : 0.0,
            .frame_count = s->depth,
            .frames = frames,
        };
    }
    *out = (SleepyCallstacks){ .count = n, .items = rows };
    return SLEEPY_OK;
}

static bool thread_selected(const SleepyCapture *c, unsigned tid)
{
    for (int i = 0; i < c->thread_filter.count; i++)
        if (c->thread_filter.items[i] == tid)
            return true;
    return false;
}

SleepyErr sleepy_capture_threads(SleepyCapture *c, SleepyThreads *out)
{
    const Model *m = c->model;
    ARENA_SCOPE(scope, &c->scratch);
    Table totals;
    table_init(&totals, &c->scratch, KEY_U64, sizeof(double));
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        for (int t = 0; t < s->thread_count; t++) {
            double *total;
            if (table_put(&totals, KEY_U(s->threads[t].tid), (void **)&total) != OK)
                return core_fail_memory();
            *total += s->threads[t].count;
        }
    }
    arena_reset(&c->threads_arena, 0);
    SleepyThreadRow *rows = ARENA_NEW(&c->threads_arena, SleepyThreadRow, m->threads.count + 1);
    if (!rows)
        return core_fail_memory();
    for (int i = 0; i < m->threads.count; i++) {
        const ThreadName *t = &m->threads.items[i];
        const double *total = table_get(&totals, KEY_U(t->tid));
        rows[i] = (SleepyThreadRow){ t->tid, t->name, total ? *total : 0.0, thread_selected(c, t->tid) };
    }
    *out = (SleepyThreads){ .count = m->threads.count, .items = rows };
    return SLEEPY_OK;
}

SleepyErr sleepy_capture_set_threads(SleepyCapture *c, const unsigned *tids, int count)
{
    if (count < 0 || (count > 0 && !tids))
        return core_fail(SLEEPY_ERR_INVALID, "Invalid thread list");
    ARENA_SCOPE(scope, &c->scratch);
    unsigned *sorted = ARENA_NEW(&c->scratch, unsigned, count + 1);
    if (!sorted)
        return core_fail_memory();
    int n = 0;
    for (int i = 0; i < count; i++) {
        int k = 0;
        while (k < n && sorted[k] < tids[i])
            k++;
        if (k < n && sorted[k] == tids[i])
            continue;
        mem_move(sorted + k + 1, sorted + k, (size_t)(n - k) * sizeof *sorted);
        sorted[k] = tids[i];
        n++;
    }
    arena_reset(&c->thread_arena, 0);
    array_init(&c->thread_filter, &c->thread_arena);
    if (array_reserve(&c->thread_filter, n + 1) != OK)
        return core_fail_memory();
    mem_copy(c->thread_filter.items, sorted, (size_t)n * sizeof *sorted);
    c->thread_filter.count = n;
    return scan(c, c->model, c->root, (Progress){ 0 });
}

typedef struct ThreadSums {
    unsigned tid;
    double exclusive, inclusive;
} ThreadSums;

static int tid_order(void *ctx, int a, int b)
{
    const ThreadSums *t = ctx;
    return t[a].tid < t[b].tid ? -1 : t[a].tid > t[b].tid;
}

static int sums_order(void *ctx, int a, int b)
{
    const ThreadSums *t = ctx;
    if (t[a].exclusive != t[b].exclusive)
        return t[a].exclusive > t[b].exclusive ? -1 : 1;
    return t[a].inclusive > t[b].inclusive ? -1 : t[a].inclusive < t[b].inclusive;
}

SleepyErr sleepy_capture_function_threads(SleepyCapture *c, unsigned long long address, SleepyThreadSamples *out)
{
    int target;
    SleepyErr e = symbol_at(c, address, &target);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    ARENA_SCOPE(scope, &c->scratch);
    Table index;
    table_init(&index, &c->scratch, KEY_U64, sizeof(int));
    ARRAY(ThreadSums) sums;
    array_init(&sums, &c->scratch);
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        for (int n = 0; n < s->depth; n++) {
            if (s->frames[n].symbol == target) {
                for (int t = 0; t < s->thread_count; t++) {
                    if (c->thread_filter.count && !thread_selected(c, s->threads[t].tid))
                        continue;
                    int before = index.count;
                    int *at;
                    if (table_put(&index, KEY_U(s->threads[t].tid), (void **)&at) != OK)
                        return core_fail_memory();
                    if (index.count > before) {
                        *at = sums.count;
                        if (array_push(&sums, ((ThreadSums){ s->threads[t].tid, 0, 0 })) != OK)
                            return core_fail_memory();
                    }
                    if (n == 0)
                        sums.items[*at].exclusive += s->threads[t].count;
                    sums.items[*at].inclusive += s->threads[t].count;
                }
                break;   // once per stack, for recursion
            }
            if (s->frames[n].symbol == c->root)
                break;
        }
    }
    int count = sums.count;
    int *order = ARENA_NEW(&c->scratch, int, count + 1);
    if (!order)
        return core_fail_memory();
    for (int i = 0; i < count; i++)
        order[i] = i;
    if (sort_ints(order, count, tid_order, sums.items, &c->scratch) != OK)
        return core_fail_memory();
    double total = 0;
    for (int i = 0; i < count; i++)
        total += sums.items[order[i]].inclusive;
    if (sort_ints(order, count, sums_order, sums.items, &c->scratch) != OK)
        return core_fail_memory();
    arena_reset(&c->samples_arena, 0);
    SleepyThreadSample *rows = ARENA_NEW(&c->samples_arena, SleepyThreadSample, count + 1);
    if (!rows)
        return core_fail_memory();
    for (int i = 0; i < count; i++) {
        const ThreadSums *t = &sums.items[order[i]];
        Str name = STR(L"-");
        for (int k = 0; k < m->threads.count; k++)
            if (m->threads.items[k].tid == t->tid)
                name = m->threads.items[k].name;
        rows[i] = (SleepyThreadSample){
            .tid = t->tid,
            .name = name,
            .exclusive = t->exclusive,
            .inclusive = t->inclusive,
            .exclusive_pct = total > 0 ? t->exclusive * 100.0 / total : 0.0,
            .inclusive_pct = total > 0 ? t->inclusive * 100.0 / total : 0.0,
        };
    }
    *out = (SleepyThreadSamples){ .count = count, .items = rows, .total = total };
    return SLEEPY_OK;
}

SleepyErr sleepy_capture_lines(SleepyCapture *c, SleepyStr file, SleepyLines *out)
{
    SleepyErr e = check_str(file);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    int id = 0;
    while (id < m->files.count && !str_eq(m->files.items[id], file))
        id++;
    if (id == m->files.count)
        return core_fail(SLEEPY_ERR_NOT_FOUND, "No such source file in the capture");
    // From the leaves of the stacks in the view, as Exclusive in the lists.
    long long size = 0;
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (s->included && m->symbols.items[s->frames[0].symbol].file == id && s->frames[0].line >= size)
            size = (long long)s->frames[0].line + 1;
    }
    if (size > 0x7FFFFFFF)
        return core_fail_memory();
    arena_reset(&c->lines_arena, 0);
    double *counts = ARENA_NEW(&c->lines_arena, double, size + 1);
    if (!counts)
        return core_fail_memory();
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (s->included && m->symbols.items[s->frames[0].symbol].file == id)
            counts[s->frames[0].line] += s->weight;
    }
    *out = (SleepyLines){ .count = (int)size, .samples = counts };
    return SLEEPY_OK;
}

SleepyErr sleepy_capture_statistics(SleepyCapture *c, SleepyStats *out)
{
    const Model *m = c->model;
    *out = (SleepyStats){
        .path = path_str(&c->path),
        .target = m->target,
        .duration_s = m->duration,
        .has_minidump = m->has_minidump,
        .line_count = m->stats.count,
        .lines = m->stats.items,
    };
    return SLEEPY_OK;
}

SleepyErr sleepy_capture_names(SleepyCapture *c, SleepyNames *out)
{
    const Model *m = c->model;
    *out = (SleepyNames){
        .functions = { m->names.count, m->names.items },
        .modules = { m->modules.count, m->modules.items },
        .source_files = { m->files.count, m->files.items },
    };
    return SLEEPY_OK;
}

// ---- View state --------------------------------------------------------------------------

SleepyErr sleepy_capture_set_root(SleepyCapture *c, unsigned long long address)
{
    int root;
    SleepyErr e = symbol_at(c, address, &root);
    if (e == SLEEPY_OK)
        e = scan(c, c->model, root, (Progress){ 0 });
    if (e == SLEEPY_OK)
        c->root = root;
    return e;
}

void sleepy_capture_reset_root(SleepyCapture *c)
{
    c->root = -1;
    (void)scan(c, c->model, -1, (Progress){ 0 });
}

bool sleepy_capture_root(SleepyCapture *c, unsigned long long *address)
{
    if (c->root >= 0 && address)
        *address = c->model->symbols.items[c->root].address;
    return c->root >= 0;
}

SleepyErr sleepy_capture_set_collapse_os(SleepyCapture *c, bool collapse, SleepyProgressFn progress, void *ctx)
{
    return reload(c, collapse, false, (Progress){ progress, ctx });
}

bool sleepy_capture_collapse_os(SleepyCapture *c)
{
    return c->collapse_os;
}

SleepyErr sleepy_capture_set_os_function(SleepyCapture *c, SleepyStr name, bool collapsed, SleepyProgressFn progress,
                                         void *ctx)
{
    SleepyErr e = check_str(name);
    if (e == SLEEPY_OK)
        e = os_change(&os_functions, name, false, collapsed);
    if (e == SLEEPY_OK)
        e = reload(c, c->collapse_os, false, (Progress){ progress, ctx });
    return e;
}

SleepyErr sleepy_capture_set_os_module(SleepyCapture *c, SleepyStr name, bool collapsed, SleepyProgressFn progress,
                                       void *ctx)
{
    SleepyErr e = check_str(name);
    if (e == SLEEPY_OK)
        e = os_change(&os_modules, name, true, collapsed);
    if (e == SLEEPY_OK)
        e = reload(c, c->collapse_os, false, (Progress){ progress, ctx });
    return e;
}

SleepyErr sleepy_capture_set_filters(SleepyCapture *c, const SleepyFilters *filters)
{
    if (!filters)
        return core_fail(SLEEPY_ERR_INVALID, "No filters");
    SleepyErr e = check_str(filters->name);
    if (e == SLEEPY_OK)
        e = check_str(filters->module);
    if (e == SLEEPY_OK)
        e = check_str(filters->source_file);
    if (e != SLEEPY_OK)
        return e;
    // Through the scratch arena: they may be the current filters.
    ARENA_SCOPE(scope, &c->scratch);
    Str name, module, file;
    if (str_copy(&c->scratch, filters->name, &name) != OK || str_copy(&c->scratch, filters->module, &module) != OK ||
        str_copy(&c->scratch, filters->source_file, &file) != OK)
        return core_fail_memory();
    arena_reset(&c->filter_arena, 0);
    if (str_copy(&c->filter_arena, name, &c->filter_name) != OK || str_copy(&c->filter_arena, module, &c->filter_module) != OK ||
        str_copy(&c->filter_arena, file, &c->filter_file) != OK)
        return core_fail_memory();
    apply_filters(c, c->model);
    return SLEEPY_OK;
}
