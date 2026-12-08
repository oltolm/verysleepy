// What every GUI file builds on: the Win32 headers, Err, DEFER, arenas and pools, counted
// strings and buffers, printf into them, console output, and the containers (ring, hash set,
// hash map). Nothing here uses the C runtime's strings, stdio or heap, and its formatting only
// through buf_printf; the end of this file poisons them for every file that includes it.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sleepyapi.h"   // COUNTED_BY and SleepyStr

#define COUNTOF(a) ((int)(sizeof(a) / sizeof *(a)))

// The compiler's own; GCC emits these calls for struct copies anyway.
#define mem_copy(d, s, n) __builtin_memcpy((d), (s), (n))
#define mem_move(d, s, n) __builtin_memmove((d), (s), (n))
#define mem_zero(d, n) __builtin_memset((d), 0, (n))

// Stand-in for C2y defer: runs fn(&variable) at scope exit, in reverse declaration order.
// Fibers must return normally to release: DeleteFiber on a suspended fiber skips the cleanups.
#define DEFER(fn) __attribute__((cleanup(fn)))

typedef enum [[nodiscard]] {
    OK = 0,
    ERR_WIN32,      // a Win32 call failed; GetLastError() right after says why
    ERR_COM,        // a COM call failed
    ERR_IO,         // a file could not be read or written
    ERR_FORMAT,     // malformed input (a layout string, a number)
    ERR_CORE,       // the core failed; sleepy_last_error() on that thread says why
    ERR_CANCELLED,  // the user cancelled; not a failure
    ERR_FULL,       // an arena, buffer or container has no room left; what fitted is kept
} Err;

// ---- Scope-bound Win32 resources -------------------------------------------------------

typedef struct { HDC dc; HGDIOBJ old; } Selected;    // an object selected into dc; old is put back
typedef struct { HWND hwnd; PAINTSTRUCT ps; } Paint;  // hwnd is NULL until BeginPaint ran
typedef struct { HWND hwnd; HDC dc; } WindowDC;

static inline void defer_delete_dc(HDC *p) { if (*p) DeleteDC(*p); }
static inline void defer_delete_object(void *p) { if (*(HGDIOBJ *)p) DeleteObject(*(HGDIOBJ *)p); }
static inline void defer_deselect(Selected *p) { if (p->old) SelectObject(p->dc, p->old); }
static inline void defer_end_paint(Paint *p) { if (p->hwnd) EndPaint(p->hwnd, &p->ps); }
static inline void defer_release_dc(WindowDC *p) { if (p->dc) ReleaseDC(p->hwnd, p->dc); }
static inline void defer_close_handle(HANDLE *p) { if (*p && *p != INVALID_HANDLE_VALUE) CloseHandle(*p); }
static inline void defer_close_key(HKEY *p) { if (*p) RegCloseKey(*p); }
static inline void defer_destroy_menu(HMENU *p) { if (*p) DestroyMenu(*p); }
static inline void defer_co_free(void *p) { CoTaskMemFree(*(void **)p); }
static inline void defer_local_free(void *p) { if (*(void **)p) LocalFree(*(void **)p); }
static inline void defer_leave(CRITICAL_SECTION **p) { if (*p) LeaveCriticalSection(*p); }
static inline void defer_delete_cs(CRITICAL_SECTION *p) { DeleteCriticalSection(p); }

// ---- Arenas and pools ------------------------------------------------------------------

// One reserved address range, committed as it fills; everything in it goes at once (reset or
// release). One thread at a time.
typedef struct Arena {
    size_t used, committed;
    size_t cap;
    unsigned char *base COUNTED_BY(cap);
} Arena;

Err arena_init(Arena *a, size_t reserve);
void arena_release(Arena *a);
// Zeroed; NULL when the reservation is full.
void *arena_push(Arena *a, size_t size, size_t align);
#define ARENA_NEW(a, T, n) ((T *)arena_push((a), sizeof(T) * (size_t)(n), _Alignof(T)))
static inline size_t arena_mark(const Arena *a) { return a->used; }
void arena_reset(Arena *a, size_t mark);

// Resets the arena to where it was when the scope began.
typedef struct { Arena *a; size_t mark; } ArenaScope;
#define ARENA_SCOPE(name, arena) ArenaScope name DEFER(defer_arena_scope) = { (arena), arena_mark(arena) }
static inline void defer_arena_scope(ArenaScope *s) { arena_reset(s->a, s->mark); }
static inline void defer_arena_release(Arena *a) { arena_release(a); }

// Fixed-size objects with their own lifetimes, carved from an arena; freed slots are reused.
typedef struct Pool {
    Arena *arena;
    size_t size;
    void *freelist;
    int live;
} Pool;

void pool_init(Pool *p, Arena *a, size_t size);
void *pool_get(Pool *p);   // zeroed; NULL when the arena is full
void pool_put(Pool *p, void *obj);

// ---- Counted strings and buffers -------------------------------------------------------

// A view: chars are not NUL-terminated as far as any code here is concerned. The core's own type.
typedef SleepyStr Str;
#define STR(lit) ((Str){ COUNTOF(lit) - 1, (lit) })
#define STR_INIT(lit) { COUNTOF(lit) - 1, (lit) }

// Owned storage of a fixed capacity. Puts that do not fit set over and keep what fits, so a
// sequence of puts is checked once with buf_err. One slot is kept for the terminator that
// buf_cstr writes at a Win32 call.
typedef struct Buf {
    int len;
    bool over;
    int cap;
    wchar_t *chars COUNTED_BY(cap);
} Buf;
#define BUF(name, n) wchar_t name##_mem[(n)]; Buf name = { 0, false, (n), name##_mem }

Err buf_in_arena(Arena *a, int cap, Buf *out);
static inline Str buf_str(const Buf *b) { return (Str){ b->len, b->chars }; }
static inline Err buf_err(const Buf *b) { return b->over ? ERR_FULL : OK; }
static inline void buf_clear(Buf *b) { b->len = 0; b->over = false; }
void buf_put(Buf *b, Str s);
void buf_putc(Buf *b, wchar_t c);
// printf, appending; cut to what fits, setting over. fmt is a narrow literal that GCC checks
// (the dead call; it evaluates nothing) and that is then widened: %ls and %.*ls with STR_ARG
// take wide strings, %s narrow ones.
[[gnu::format(gnu_printf, 1, 2)]] static inline void printf_check_(const char *fmt, ...) { (void)fmt; }
#define PRINTF_CHECK(fmt, ...) if (0) printf_check_(fmt __VA_OPT__(,) __VA_ARGS__)
#define buf_printf(b, fmt, ...) \
    do { PRINTF_CHECK(fmt __VA_OPT__(,) __VA_ARGS__); buf_printf_((b), L"" fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
void buf_printf_(Buf *b, const wchar_t *fmt, ...);
void buf_vprintf_(Buf *b, const wchar_t *fmt, va_list ap);
#define STR_ARG(s) (s).len, (s).chars
// The text so far, terminated for a Win32 call; valid until the next change to b.
const wchar_t *buf_cstr(Buf *b);
// For a Win32 call that writes into the buffer: room for it, and its count afterwards.
static inline wchar_t *buf_room(Buf *b) { return b->chars + b->len; }
static inline int buf_room_len(const Buf *b) { return b->cap - b->len; }   // including the terminator
void buf_wrote(Buf *b, int n);

bool str_eq(Str a, Str b);
bool str_eq_nocase(Str a, Str b);
int str_cmp(Str a, Str b);               // ordinal: <0, 0, >0
int str_cmp_nocase(Str a, Str b);
int str_find(Str hay, Str needle);       // -1 when absent
int str_find_nocase(Str hay, Str needle);
int str_find_char(Str s, wchar_t c);     // -1 when absent
int str_rfind_char(Str s, wchar_t c);
bool str_starts(Str s, Str prefix);
bool str_ends(Str s, Str suffix);
Str str_sub(Str s, int from, int len);   // clamped to s
Str str_trim(Str s);                     // spaces, tabs, CR, LF at both ends
// A view of NUL-terminated text a Win32 call or a system structure handed us (NULL: empty).
Str str_from_win32(const wchar_t *p, int max);
// The whole string as a number in base 2..16 (base 16 takes a 0x prefix); ERR_FORMAT otherwise.
Err str_to_u64(Str s, int base, unsigned long long *out);
Err str_to_int(Str s, int *out);         // optional leading '-'
Err str_copy(Arena *a, Str s, Str *out); // a copy in the arena
unsigned long long str_hash(Str s);      // 64-bit; the tables use it too

// A file path with its own storage, counted; path_cstr terminates it for a Win32 call.
enum { PATH_CAP = 1024 };
typedef struct Path { int len; wchar_t chars[PATH_CAP]; } Path;
Err path_set(Path *p, Str s);            // ERR_FULL when it does not fit (p unchanged)
static inline Str path_str(const Path *p) { return (Str){ p->len, p->chars }; }
const wchar_t *path_cstr(Path *p);

// UTF-8 bytes, for Scintilla and the console.
typedef struct Bytes {
    int len;
    bool over;
    int cap;
    char *chars COUNTED_BY(cap);
} Bytes;
Err bytes_in_arena(Arena *a, int cap, Bytes *out);
void bytes_put(Bytes *b, const char *p, int n);
void bytes_put_str(Bytes *b, Str s);     // as UTF-8
const char *bytes_cstr(Bytes *b);
static inline Err bytes_err(const Bytes *b) { return b->over ? ERR_FULL : OK; }
static inline void bytes_clear(Bytes *b) { b->len = 0; b->over = false; }
#define BYTES(name, n) char name##_mem[(n)]; Bytes name = { 0, false, (n), name##_mem }

// ---- Console output (the --auto verdicts and diagnostics) ------------------------------

// Uses the standard output or the console the program was started from; false for neither.
bool out_init(void);
void out_line(Str s);
static inline void out_buf(const Buf *b) { out_line(buf_str(b)); }
// One line, cut at 1024.
#define out_printf(fmt, ...) \
    do { PRINTF_CHECK(fmt __VA_OPT__(,) __VA_ARGS__); out_printf_(L"" fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
void out_printf_(const wchar_t *fmt, ...);

// ---- Containers ------------------------------------------------------------------------
// All of them take their storage from an arena: what they outgrow stays there until the arena
// is reset, so give each container an arena whose lifetime matches its own.

static inline Err err_(Err e) { return e; }   // makes a macro's result a call, so nodiscard applies

// Grown storage for an array or deque: the old items copied in order, cap doubled (at least need).
void *grow_(Arena *a, const void *items, int start, int count, int *cap, int need, size_t elem, size_t align);

// Array (also the stack): items[0..count).
#define ARRAY(T) struct { int count; int cap; Arena *arena; T *items COUNTED_BY(cap); }
#define array_init(arr, a) ((arr)->count = (arr)->cap = 0, (arr)->items = NULL, (arr)->arena = (a))
#define array_reserve(arr, n) err_(({ __auto_type r_ = (arr); Err e_ = OK; int n_ = (n); \
        if (n_ > r_->cap) { int c_ = r_->cap; \
            void *p_ = grow_(r_->arena, r_->items, 0, r_->count, &c_, n_, sizeof *r_->items, _Alignof(typeof(*r_->items))); \
            if (p_) { r_->items = p_; r_->cap = c_; } else e_ = ERR_FULL; } e_; }))
#define array_push(arr, v) err_(({ __auto_type q_ = (arr); Err f_ = array_reserve(q_, q_->count + 1); \
        if (f_ == OK) { q_->items[q_->count++] = (v); } \
        f_; }))
#define array_pop(arr) ((arr)->items[--(arr)->count])
#define array_top(arr) ((arr)->items[(arr)->count - 1])
#define array_clear(arr) ((arr)->count = 0)
// Removes item i, keeping the order of the rest.
#define array_remove(arr, i) do { __auto_type r_ = (arr); int i_ = (i); \
        mem_move(r_->items + i_, r_->items + i_ + 1, (size_t)(r_->count - i_ - 1) * sizeof *r_->items); \
        r_->count--; } while (0)

// Deque (also the queue and the bounded ring): items in order from start, wrapping at cap.
// limit > 0: pushing at the back when full drops the front.
#define DEQUE(T) struct { int start; int count; int limit; int cap; Arena *arena; T *items COUNTED_BY(cap); }
#define deque_init(d, a, lim) ((d)->start = (d)->count = (d)->cap = 0, (d)->items = NULL, (d)->arena = (a), (d)->limit = (lim))
#define deque_at(d, i) ((d)->items[((d)->start + (i)) % (d)->cap])
#define deque_grow_(d) err_(({ __auto_type g_ = (d); Err e_ = OK; \
        if (g_->count == g_->cap) { int c_ = g_->cap; \
            void *p_ = grow_(g_->arena, g_->items, g_->start, g_->count, &c_, g_->count + 1, sizeof *g_->items, _Alignof(typeof(*g_->items))); \
            if (p_) { g_->items = p_; g_->cap = c_; g_->start = 0; } else e_ = ERR_FULL; } e_; }))
#define deque_push_back(d, v) err_(({ __auto_type q_ = (d); \
        if (q_->limit && q_->count == q_->limit) { q_->start = (q_->start + 1) % q_->cap; q_->count--; } \
        Err f_ = deque_grow_(q_); \
        if (f_ == OK) { deque_at(q_, q_->count) = (v); q_->count++; } \
        f_; }))
#define deque_push_front(d, v) err_(({ __auto_type q_ = (d); Err f_ = deque_grow_(q_); \
        if (f_ == OK) { q_->start = (q_->start + q_->cap - 1) % q_->cap; q_->count++; deque_at(q_, 0) = (v); } f_; }))
#define deque_pop_front(d) ({ __auto_type q_ = (d); __auto_type v_ = deque_at(q_, 0); \
        q_->start = (q_->start + 1) % q_->cap; q_->count--; v_; })
#define deque_pop_back(d) ({ __auto_type q_ = (d); q_->count--; deque_at(q_, q_->count); })
#define deque_truncate(d, n) do { if ((n) < (d)->count) (d)->count = (n); } while (0)
#define deque_clear(d) ((d)->start = (d)->count = 0)

// Intrusive doubly linked list: a Link inside each element, a Link as the head. Elements
// usually come from a Pool.
typedef struct Link { struct Link *prev, *next; } Link;
static inline void list_init(Link *head) { head->prev = head->next = head; }
static inline bool list_empty(const Link *head) { return head->next == head; }
static inline void list_insert_after(Link *at, Link *l) { l->prev = at; l->next = at->next; at->next->prev = l; at->next = l; }
static inline void list_push_back(Link *head, Link *l) { list_insert_after(head->prev, l); }
static inline void list_push_front(Link *head, Link *l) { list_insert_after(head, l); }
static inline void list_remove(Link *l) { l->prev->next = l->next; l->next->prev = l->prev; l->prev = l->next = l; }
#define LIST_ENTRY(link, T, field) ((T *)((char *)(link) - offsetof(T, field)))
#define LIST_FOR(it, head) for (Link *it = (head)->next, *it##_next = it->next; it != (head); it = it##_next, it##_next = it->next)

// Hash table: open addressing with linear probing, keys of one kind (64-bit or string), values
// of a fixed size (0 for a set). String keys are copied into the table's arena. It grows by
// rehashing at half full. Deletion shifts entries back, so there are no tombstones.
typedef enum { KEY_U64, KEY_STR } KeyKind;
typedef struct { unsigned long long u; Str s; } Key;
#define KEY_U(v) ((Key){ .u = (v) })
#define KEY_S(str) ((Key){ .s = (str) })

typedef struct Table {
    KeyKind kind;
    int count;
    size_t value_size;
    Arena *arena;
    int cap;                                      // a power of two, or 0 before the first put
    unsigned long long *hashes COUNTED_BY(cap);   // 0: empty slot
    Key *keys COUNTED_BY(cap);
    unsigned char *values;                        // value_size bytes per slot
} Table;

void table_init(Table *t, Arena *a, KeyKind kind, size_t value_size);
// Inserts or finds the key; *value (may be NULL) is its value's storage, zeroed when new.
Err table_put(Table *t, Key k, void **value);
void *table_get(const Table *t, Key k);           // the value's storage; NULL when absent
bool table_has(const Table *t, Key k);
void table_remove(Table *t, Key k);
void table_clear(Table *t);
// Iteration: for (int i = table_next(t, -1); i >= 0; i = table_next(t, i)) uses t->keys[i] and table_value(t, i).
int table_next(const Table *t, int i);
static inline void *table_value(const Table *t, int i) { return t->values + (size_t)i * t->value_size; }

// Set and multiset on the table.
#define set_init(t, a, kind) table_init((t), (a), (kind), 0)
static inline Err set_add(Table *t, Key k) { return table_put(t, k, NULL); }
#define multiset_init(t, a, kind) table_init((t), (a), (kind), sizeof(int))
Err multiset_add(Table *t, Key k, int n);         // n < 0 removes; a count of 0 drops the key
int multiset_count(const Table *t, Key k);

// Stable merge sort of n ints by cmp (<0, 0, >0); scratch lends n ints for the call.
Err sort_ints(int *items, int n, int (*cmp)(void *ctx, int a, int b), void *ctx, Arena *scratch);

// ---- The C runtime is not used here ----------------------------------------------------
#pragma GCC poison strlen strnlen strcpy strncpy strcat strncat strcmp strncmp stricmp _stricmp strstr strchr strrchr strdup _strdup
#pragma GCC poison wcslen wcsnlen wcscpy wcsncpy wcscat wcsncat wcscmp wcsncmp wcsicmp _wcsicmp _wcsnicmp wcsstr wcschr wcsrchr _wcsdup
#pragma GCC poison printf fprintf sprintf snprintf vsnprintf vprintf wprintf fwprintf swprintf _snwprintf vswprintf _vsnwprintf
#pragma GCC poison puts fputs fputws putchar fopen _wfopen freopen _wfreopen fclose fread fwrite fgets fflush setvbuf
#pragma GCC poison malloc calloc realloc free qsort bsearch atoi atol atof strtol strtoul strtoull strtod
#pragma GCC poison wcstol wcstoul wcstoull wcstod _wtoi _wtol memcmp
#pragma GCC poison lstrlenW lstrcpyW lstrcpynW lstrcatW lstrcmpW lstrcmpiW lstrlenA lstrcpyA lstrcmpA
#pragma GCC poison HeapAlloc HeapReAlloc LocalAlloc LocalReAlloc
