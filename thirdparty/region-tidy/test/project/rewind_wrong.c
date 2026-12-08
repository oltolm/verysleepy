typedef unsigned long size_t;

typedef struct Arena { size_t used; unsigned char *base; } Arena;

void *arena_push(Arena *a, size_t size) { void *p = a->base + a->used; a->used += size; return p; }
size_t arena_mark(const Arena *a) { return a->used; }
void arena_reset(Arena *a, size_t mark);
void arena_release(Arena *a);

typedef struct { Arena *a; size_t mark; } ArenaScope;
static inline void scope_end(ArenaScope *s) { arena_reset(s->a, s->mark); }
#define SCOPE(name, arena) ArenaScope name __attribute__((cleanup(scope_end))) = { (arena), arena_mark(arena) }

typedef struct { const char *chars; int len; } str;

str str_copy(Arena *a, str in) { char *c = arena_push(a, in.len); return (str){ c, in.len }; }
void copy_out(Arena *a, str in, str *out) { *out = str_copy(a, in); }

void after_reset(Arena *a)
{
        int *p = arena_push(a, 4);

        arena_reset(a, 0);
        *p = 1;
}

void after_mark(Arena *a)
{
        size_t m = arena_mark(a);
        int *p = arena_push(a, 4);

        arena_reset(a, m);
        *p = 1;
}

void before_mark(Arena *a)
{
        int *p = arena_push(a, 4);
        size_t m = arena_mark(a);

        arena_reset(a, m);
        *p = 1;
}

void after_release(Arena *a)
{
        int *p = arena_push(a, 4);

        arena_release(a);
        *p = 1;
}

void other_arena(Arena *a, Arena *b)
{
        int *p = arena_push(a, 4);

        arena_reset(b, 0);
        *p = 1;
}

void scope_kept(Arena *a)
{
        int *p;

        {
                SCOPE(s, a);
                p = arena_push(a, 4);
        }

        *p = 1;
}

void scope_before(Arena *a)
{
        int *p = arena_push(a, 4);

        {
                SCOPE(s, a);
                int *q = arena_push(a, 4);

                *q = 2;
        }

        *p = 1;
}

int string_kept(Arena *a, str in)
{
        str s;

        {
                SCOPE(t, a);
                s = str_copy(a, in);
        }

        return s.chars[0];
}

int string_out(Arena *a, str in)
{
        str s;

        copy_out(a, in, &s);
        arena_reset(a, 0);
        return s.chars[0];
}

int compared(Arena *a)
{
        int *p = arena_push(a, 4);

        arena_reset(a, 0);
        return p != 0 && p == arena_push(a, 4);
}
