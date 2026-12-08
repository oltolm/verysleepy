// Err, DEFER, arenas, scratch and pools: the part of base.h that code which keeps using the C
// runtime (vendored libraries) can include, as it poisons nothing.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "sleepyapi.h"   // COUNTED_BY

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

// Scratch: temporaries in one of the running fiber's two scratch arenas, given back when the
// scope ends. conflicts are the arenas the caller keeps results in, which may be scratch arenas
// of an outer scope; the scratch is none of them. Each fiber (or thread) has its own, released
// when it ends.
typedef struct Scratch { Arena *arena; size_t mark; } Scratch;
// ERR_FULL when conflicts cover both arenas or none can be reserved.
Err scratch_begin(Arena *const *conflicts, int count, Scratch *out);
void scratch_end(Scratch *s);   // nothing for a scratch that did not begin
#define SCRATCH(name) Scratch name DEFER(scratch_end) = { 0 }
// For a DLL that is unloaded: stops the release callbacks, which live in it.
void scratch_shutdown(void);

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
