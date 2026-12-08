// Arenas, pools, counted strings and buffers, formatting, console output, containers.
#include <wchar.h>   // __mingw_vsnwprintf, before base.h poisons the rest
#include "base.h"

// ---- Arenas and pools ------------------------------------------------------------------

enum { COMMIT_STEP = 64 * 1024 };

Err arena_init(Arena *a, size_t reserve)
{
    reserve = (reserve + COMMIT_STEP - 1) / COMMIT_STEP * COMMIT_STEP;
    unsigned char *p = VirtualAlloc(NULL, reserve, MEM_RESERVE, PAGE_NOACCESS);
    if (!p)
        return ERR_WIN32;
    *a = (Arena){ .used = 0, .committed = 0, .cap = reserve, .base = p };
    return OK;
}

void arena_release(Arena *a)
{
    if (a->base)
        VirtualFree(a->base, 0, MEM_RELEASE);
    *a = (Arena){ 0 };
}

void *arena_push(Arena *a, size_t size, size_t align)
{
    size_t at = (a->used + align - 1) & ~(align - 1);
    if (at > a->cap || size > a->cap - at)
        return NULL;
    size_t end = at + size;
    if (end > a->committed) {
        size_t to = (end + COMMIT_STEP - 1) / COMMIT_STEP * COMMIT_STEP;
        if (to > a->cap)
            to = a->cap;
        if (!VirtualAlloc(a->base + a->committed, to - a->committed, MEM_COMMIT, PAGE_READWRITE))
            return NULL;
        a->committed = to;
    }
    a->used = end;
    mem_zero(a->base + at, size);   // a reset leaves old contents behind
    return a->base + at;
}

void arena_reset(Arena *a, size_t mark)
{
    if (mark <= a->used)
        a->used = mark;
}

// The running fiber's scratch arenas; the first holds this.
typedef struct { Arena arenas[2]; } ScratchSet;
#define SCRATCH_RESERVE ((size_t)256 << 20)

static INIT_ONCE scratch_once = INIT_ONCE_STATIC_INIT;
static DWORD scratch_slot = FLS_OUT_OF_INDEXES;

static void WINAPI scratch_release(void *p)
{
    ScratchSet *set = p;
    if (!set)
        return;
    Arena first = set->arenas[0];
    arena_release(&set->arenas[1]);
    arena_release(&first);
}

static BOOL CALLBACK scratch_alloc_slot(INIT_ONCE *once, void *param, void **context)
{
    (void)once, (void)param, (void)context;
    scratch_slot = FlsAlloc(scratch_release);
    return scratch_slot != FLS_OUT_OF_INDEXES;
}

Err scratch_begin(Arena *const *conflicts, int count, Scratch *out)
{
    *out = (Scratch){ 0 };
    if (!InitOnceExecuteOnce(&scratch_once, scratch_alloc_slot, NULL, NULL))
        return ERR_FULL;
    ScratchSet *set = FlsGetValue(scratch_slot);
    if (!set) {
        Arena first;
        if (arena_init(&first, SCRATCH_RESERVE) != OK)
            return ERR_FULL;
        set = ARENA_NEW(&first, ScratchSet, 1);   // the first push of a fresh arena fits
        set->arenas[0] = first;
        if (arena_init(&set->arenas[1], SCRATCH_RESERVE) != OK || !FlsSetValue(scratch_slot, set)) {
            scratch_release(set);
            return ERR_FULL;
        }
    }
    for (int i = 0; i < COUNTOF(set->arenas); i++) {
        Arena *a = &set->arenas[i];
        bool taken = false;
        for (int j = 0; j < count; j++)
            taken |= conflicts[j] == a;
        if (!taken) {
            *out = (Scratch){ a, arena_mark(a) };
            return OK;
        }
    }
    return ERR_FULL;
}

void scratch_end(Scratch *s)
{
    if (s->arena)
        arena_reset(s->arena, s->mark);
}

void scratch_shutdown(void)
{
    if (scratch_slot != FLS_OUT_OF_INDEXES)
        FlsFree(scratch_slot);
}

void pool_init(Pool *p, Arena *a, size_t size)
{
    size = size < sizeof(void *) ? sizeof(void *) : size;
    *p = (Pool){ .arena = a, .size = (size + 15) & ~(size_t)15 };
}

void *pool_get(Pool *p)
{
    void *obj = p->freelist;
    if (obj) {
        p->freelist = *(void **)obj;
        mem_zero(obj, p->size);
    } else {
        obj = arena_push(p->arena, p->size, 16);
        if (!obj)
            return NULL;
    }
    p->live++;
    return obj;
}

void pool_put(Pool *p, void *obj)
{
    if (!obj)
        return;
    *(void **)obj = p->freelist;
    p->freelist = obj;
    p->live--;
}

// ---- Buffers ---------------------------------------------------------------------------

Err buf_in_arena(Arena *a, int cap, Buf *out)
{
    wchar_t *p = ARENA_NEW(a, wchar_t, cap);
    if (!p)
        return ERR_FULL;
    *out = (Buf){ 0, false, cap, p };
    return OK;
}

void buf_put(Buf *b, Str s)
{
    int room = b->cap - 1 - b->len;
    int n = s.len;
    if (n > room) {
        n = room < 0 ? 0 : room;
        b->over = true;
    }
    mem_copy(b->chars + b->len, s.chars, (size_t)n * sizeof(wchar_t));
    b->len += n;
}

void buf_putc(Buf *b, wchar_t c)
{
    if (b->len + 1 >= b->cap) {
        b->over = true;
        return;
    }
    b->chars[b->len++] = c;
}

void buf_vprintf_(Buf *b, const wchar_t *fmt, va_list ap)
{
    int room = b->cap - b->len;   // with the terminator
    int n = __mingw_vsnwprintf(b->chars + b->len, (size_t)room, fmt, ap);
    if (n < 0 || n >= room) {
        b->over = true;
        n = n < 0 ? 0 : room - 1;
    }
    b->len += n;
}

void buf_printf_(Buf *b, const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(b, fmt, ap);
    va_end(ap);
}

const wchar_t *buf_cstr(Buf *b)
{
    b->chars[b->len < b->cap ? b->len : b->cap - 1] = 0;
    return b->chars;
}

void buf_wrote(Buf *b, int n)
{
    int room = b->cap - 1 - b->len;
    if (n < 0)
        n = 0;
    if (n > room) {
        n = room;
        b->over = true;
    }
    b->len += n;
}

// ---- Strings ---------------------------------------------------------------------------

bool str_eq(Str a, Str b)
{
    if (a.len != b.len)
        return false;
    for (int i = 0; i < a.len; i++)
        if (a.chars[i] != b.chars[i])
            return false;
    return true;
}

bool str_eq_nocase(Str a, Str b)
{
    return CompareStringOrdinal(a.chars, a.len, b.chars, b.len, TRUE) == CSTR_EQUAL;
}

int str_cmp(Str a, Str b)
{
    int n = a.len < b.len ? a.len : b.len;
    for (int i = 0; i < n; i++)
        if (a.chars[i] != b.chars[i])
            return a.chars[i] < b.chars[i] ? -1 : 1;
    return a.len < b.len ? -1 : a.len > b.len;
}

int str_cmp_nocase(Str a, Str b)
{
    return CompareStringOrdinal(a.chars, a.len, b.chars, b.len, TRUE) - CSTR_EQUAL;
}

int str_find(Str hay, Str needle)
{
    if (!needle.len)
        return 0;
    return FindStringOrdinal(FIND_FROMSTART, hay.chars, hay.len, needle.chars, needle.len, FALSE);
}

int str_find_nocase(Str hay, Str needle)
{
    if (!needle.len)
        return 0;
    return FindStringOrdinal(FIND_FROMSTART, hay.chars, hay.len, needle.chars, needle.len, TRUE);
}

int str_find_char(Str s, wchar_t c)
{
    for (int i = 0; i < s.len; i++)
        if (s.chars[i] == c)
            return i;
    return -1;
}

int str_rfind_char(Str s, wchar_t c)
{
    for (int i = s.len - 1; i >= 0; i--)
        if (s.chars[i] == c)
            return i;
    return -1;
}

bool str_starts(Str s, Str prefix)
{
    return s.len >= prefix.len && str_eq((Str){ prefix.len, s.chars }, prefix);
}

bool str_ends(Str s, Str suffix)
{
    return s.len >= suffix.len && str_eq((Str){ suffix.len, s.chars + s.len - suffix.len }, suffix);
}

Str str_sub(Str s, int from, int len)
{
    if (from < 0)
        from = 0;
    if (from > s.len)
        from = s.len;
    if (len < 0 || len > s.len - from)
        len = s.len - from;
    return (Str){ len, s.chars + from };
}

Str str_trim(Str s)
{
    int a = 0, z = s.len;
    while (a < z && (s.chars[a] == L' ' || s.chars[a] == L'\t' || s.chars[a] == L'\r' || s.chars[a] == L'\n'))
        a++;
    while (z > a && (s.chars[z - 1] == L' ' || s.chars[z - 1] == L'\t' || s.chars[z - 1] == L'\r' || s.chars[z - 1] == L'\n'))
        z--;
    return (Str){ z - a, s.chars + a };
}

Str str_from_win32(const wchar_t *p, int max)
{
    int n = 0;
    if (p)
        while (n < max && p[n])
            n++;
    return (Str){ n, p ? p : L"" };
}

Err str_to_u64(Str s, int base, unsigned long long *out)
{
    int i = 0;
    if (base == 16 && s.len > 2 && s.chars[0] == L'0' && (s.chars[1] == L'x' || s.chars[1] == L'X'))
        i = 2;
    if (i >= s.len)
        return ERR_FORMAT;
    unsigned long long v = 0;
    for (; i < s.len; i++) {
        wchar_t c = s.chars[i];
        int d = c >= L'0' && c <= L'9' ? c - L'0'
              : c >= L'a' && c <= L'f' ? c - L'a' + 10
              : c >= L'A' && c <= L'F' ? c - L'A' + 10 : 99;
        if (d >= base || v > (~0ull - (unsigned)d) / (unsigned)base)
            return ERR_FORMAT;
        v = v * (unsigned)base + (unsigned)d;
    }
    *out = v;
    return OK;
}

Err str_to_int(Str s, int *out)
{
    bool neg = s.len && s.chars[0] == L'-';
    unsigned long long v;
    if (str_to_u64(str_sub(s, neg, -1), 10, &v) != OK || v > 0x7FFFFFFFull + neg)
        return ERR_FORMAT;
    *out = neg ? (int)(0ll - (long long)v) : (int)v;
    return OK;
}

Err str_copy(Arena *a, Str s, Str *out)
{
    wchar_t *p = ARENA_NEW(a, wchar_t, s.len + 1);
    if (!p)
        return ERR_FULL;
    mem_copy(p, s.chars, (size_t)s.len * sizeof(wchar_t));
    *out = (Str){ s.len, p };
    return OK;
}

Err path_set(Path *p, Str s)
{
    if (s.len >= PATH_CAP)
        return ERR_FULL;
    mem_copy(p->chars, s.chars, (size_t)s.len * sizeof(wchar_t));
    p->len = s.len;
    return OK;
}

const wchar_t *path_cstr(Path *p)
{
    p->chars[p->len] = 0;
    return p->chars;
}

// ---- Bytes -----------------------------------------------------------------------------

Err bytes_in_arena(Arena *a, int cap, Bytes *out)
{
    char *p = ARENA_NEW(a, char, cap);
    if (!p)
        return ERR_FULL;
    *out = (Bytes){ 0, false, cap, p };
    return OK;
}

void bytes_put(Bytes *b, const char *p, int n)
{
    int room = b->cap - 1 - b->len;
    if (n > room) {
        n = room < 0 ? 0 : room;
        b->over = true;
    }
    mem_copy(b->chars + b->len, p, (size_t)n);
    b->len += n;
}

void bytes_put_str(Bytes *b, Str s)
{
    if (!s.len)
        return;
    int room = b->cap - 1 - b->len;
    int need = WideCharToMultiByte(CP_UTF8, 0, s.chars, s.len, NULL, 0, NULL, NULL);
    if (need > room) {
        b->over = true;
        return;
    }
    b->len += WideCharToMultiByte(CP_UTF8, 0, s.chars, s.len, b->chars + b->len, room, NULL, NULL);
}

const char *bytes_cstr(Bytes *b)
{
    b->chars[b->len < b->cap ? b->len : b->cap - 1] = 0;
    return b->chars;
}

// ---- Console output --------------------------------------------------------------------

static HANDLE out_handle;
static bool out_console;

bool out_init(void)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((!h || h == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS))
        h = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (!h || h == INVALID_HANDLE_VALUE)
        return false;
    DWORD mode;
    out_handle = h;
    out_console = GetConsoleMode(h, &mode);
    return true;
}

void out_line(Str s)
{
    if (!out_handle)
        return;
    DWORD n;
    if (out_console) {
        WriteConsoleW(out_handle, s.chars, (DWORD)s.len, &n, NULL);
        WriteConsoleW(out_handle, L"\r\n", 2, &n, NULL);
        return;
    }
    // A file or a pipe gets UTF-8, a piece at a time; a piece never ends inside a surrogate pair.
    char mem[4096];
    for (int at = 0; at < s.len;) {
        int take = s.len - at < 1024 ? s.len - at : 1024;
        if (take < s.len - at && s.chars[at + take - 1] >= 0xD800 && s.chars[at + take - 1] <= 0xDBFF)
            take--;
        Bytes b = { 0, false, COUNTOF(mem), mem };
        bytes_put_str(&b, (Str){ take, s.chars + at });
        WriteFile(out_handle, b.chars, (DWORD)b.len, &n, NULL);
        at += take;
    }
    WriteFile(out_handle, "\r\n", 2, &n, NULL);
}

void out_printf_(const wchar_t *fmt, ...)
{
    BUF(line, 1024);
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(&line, fmt, ap);
    va_end(ap);
    out_buf(&line);
}

// ---- Containers ------------------------------------------------------------------------

void *grow_(Arena *a, const void *items, int start, int count, int *cap, int need, size_t elem, size_t align)
{
    int old = *cap;
    int to = old < 8 ? 8 : old * 2;
    while (to < need)
        to *= 2;
    // The last thing in the arena and not wrapped: extend it where it is.
    if (items && start == 0 && (const unsigned char *)items + (size_t)old * elem == a->base + a->used &&
        arena_push(a, (size_t)(to - old) * elem, 1)) {
        *cap = to;
        return (void *)items;
    }
    unsigned char *p = arena_push(a, (size_t)to * elem, align);
    if (!p)
        return NULL;
    int first = old ? (old - start < count ? old - start : count) : 0;
    if (count) {
        mem_copy(p, (const unsigned char *)items + (size_t)start * elem, (size_t)first * elem);
        mem_copy(p + (size_t)first * elem, items, (size_t)(count - first) * elem);
    }
    *cap = to;
    return p;
}

static unsigned long long mix(unsigned long long h)
{
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return h;
}

unsigned long long str_hash(Str s)
{
    unsigned long long h = 0xcbf29ce484222325ull;   // FNV-1a over the UTF-16 units
    for (int i = 0; i < s.len; i++)
        h = (h ^ s.chars[i]) * 0x100000001b3ull;
    return mix(h);
}

static unsigned long long key_hash(KeyKind kind, Key k)
{
    return (kind == KEY_U64 ? mix(k.u) : str_hash(k.s)) | 1;   // 0 marks an empty slot
}

static bool key_eq(KeyKind kind, Key a, Key b)
{
    return kind == KEY_U64 ? a.u == b.u : str_eq(a.s, b.s);
}

static int slot_home(unsigned long long h, int cap)
{
    return (int)(h >> (64 - __builtin_ctz((unsigned)cap)));
}

static int table_find(const Table *t, Key k, unsigned long long h)
{
    int mask = t->cap - 1;
    for (int i = slot_home(h, t->cap);; i = (i + 1) & mask)
        if (!t->hashes[i] || (t->hashes[i] == h && key_eq(t->kind, t->keys[i], k)))
            return i;
}

void table_init(Table *t, Arena *a, KeyKind kind, size_t value_size)
{
    *t = (Table){ .kind = kind, .value_size = value_size, .arena = a };
}

static Err table_rehash(Table *t, int cap)
{
    unsigned long long *hashes = ARENA_NEW(t->arena, unsigned long long, cap);
    Key *keys = ARENA_NEW(t->arena, Key, cap);
    unsigned char *values = t->value_size ? arena_push(t->arena, t->value_size * (size_t)cap, 16) : NULL;
    if (!hashes || !keys || (t->value_size && !values))
        return ERR_FULL;
    Table old = *t;
    t->cap = cap;
    t->hashes = hashes;
    t->keys = keys;
    t->values = values;
    for (int i = 0; i < old.cap; i++) {
        if (!old.hashes[i])
            continue;
        int j = table_find(t, old.keys[i], old.hashes[i]);
        t->hashes[j] = old.hashes[i];
        t->keys[j] = old.keys[i];
        if (t->value_size)
            mem_copy(table_value(t, j), table_value(&old, i), t->value_size);
    }
    return OK;
}

Err table_put(Table *t, Key k, void **value)
{
    if ((t->count + 1) * 2 > t->cap) {
        Err e = table_rehash(t, t->cap ? t->cap * 2 : 16);
        if (e != OK)
            return e;
    }
    unsigned long long h = key_hash(t->kind, k);
    int i = table_find(t, k, h);
    if (!t->hashes[i]) {
        if (t->kind == KEY_STR) {
            Err e = str_copy(t->arena, k.s, &k.s);
            if (e != OK)
                return e;
        }
        t->hashes[i] = h;
        t->keys[i] = k;
        if (t->value_size)
            mem_zero(table_value(t, i), t->value_size);
        t->count++;
    }
    if (value)
        *value = t->value_size ? table_value(t, i) : NULL;
    return OK;
}

void *table_get(const Table *t, Key k)
{
    if (!t->cap)
        return NULL;
    int i = table_find(t, k, key_hash(t->kind, k));
    return t->hashes[i] ? table_value(t, i) : NULL;
}

bool table_has(const Table *t, Key k)
{
    return t->cap && t->hashes[table_find(t, k, key_hash(t->kind, k))];
}

void table_remove(Table *t, Key k)
{
    if (!t->cap)
        return;
    int mask = t->cap - 1, i = table_find(t, k, key_hash(t->kind, k));
    if (!t->hashes[i])
        return;
    // Backward shift: an entry later in the run moves into the gap unless its home lies
    // cyclically in (gap, entry].
    for (int j = i;;) {
        j = (j + 1) & mask;
        if (!t->hashes[j])
            break;
        int h = slot_home(t->hashes[j], t->cap);
        if (i <= j ? (i < h && h <= j) : (i < h || h <= j))
            continue;
        t->hashes[i] = t->hashes[j];
        t->keys[i] = t->keys[j];
        if (t->value_size)
            mem_copy(table_value(t, i), table_value(t, j), t->value_size);
        i = j;
    }
    t->hashes[i] = 0;
    t->count--;
}

void table_clear(Table *t)
{
    if (t->cap)
        mem_zero(t->hashes, (size_t)t->cap * sizeof *t->hashes);
    t->count = 0;
}

int table_next(const Table *t, int i)
{
    for (i++; i < t->cap; i++)
        if (t->hashes[i])
            return i;
    return -1;
}

Err multiset_add(Table *t, Key k, int n)
{
    int *count;
    Err e = table_put(t, k, (void **)&count);
    if (e != OK)
        return e;
    *count += n;
    if (*count <= 0)
        table_remove(t, k);
    return OK;
}

int multiset_count(const Table *t, Key k)
{
    const int *count = table_get(t, k);
    return count ? *count : 0;
}


// ---- Sorting ---------------------------------------------------------------------------

Err sort_ints(int *items, int n, int (*cmp)(void *ctx, int a, int b), void *ctx, Arena *scratch)
{
    if (n < 2)
        return OK;
    ARENA_SCOPE(scope, scratch);
    int *tmp = ARENA_NEW(scratch, int, n);
    if (!tmp)
        return ERR_FULL;
    // Bottom-up: runs of width 1, 2, 4, ... merged back and forth between the two arrays.
    int *from = items, *to = tmp;
    for (int width = 1; width < n; width *= 2) {
        for (int lo = 0; lo < n; lo += 2 * width) {
            int mid = lo + width < n ? lo + width : n, hi = lo + 2 * width < n ? lo + 2 * width : n;
            int i = lo, j = mid, k = lo;
            while (i < mid && j < hi)
                to[k++] = cmp(ctx, from[j], from[i]) < 0 ? from[j++] : from[i++];
            while (i < mid)
                to[k++] = from[i++];
            while (j < hi)
                to[k++] = from[j++];
        }
        int *t = from;
        from = to;
        to = t;
    }
    if (from != items)
        mem_copy(items, from, (size_t)n * sizeof *items);
    return OK;
}
