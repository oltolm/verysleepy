#define IN(region) __attribute__((annotate("region.in." #region)))

typedef unsigned long size_t;

typedef struct Arena { size_t used; unsigned char *base; } Arena;

size_t arena_mark(const Arena *a) { return a->used; }
void arena_reset(Arena *a, size_t mark);
void *grow(Arena *a, void *items, int count, int *cap, int need);

typedef struct { int count; int cap; Arena *arena; int *items IN(arena); } ints;

#define array_init(arr, a) ((arr)->count = (arr)->cap = 0, (arr)->items = 0, (arr)->arena = (a))
#define array_push(arr, v) ({ __auto_type q_ = (arr); \
        if (q_->count == q_->cap) { int c_ = q_->cap; \
            q_->items = grow(q_->arena, q_->items, q_->count, &c_, q_->count + 1); \
            q_->cap = c_; } \
        q_->items[q_->count++] = (v); 0; })

typedef struct { Arena *arena; int *slots IN(arena); } table;

void table_init(table *t, Arena *a) { *t = (table){ .arena = a }; }
int *table_slot(table *t) { return t->slots; }

void list_reset(Arena *a)
{
        ints xs;

        array_init(&xs, a);
        array_push(&xs, 1);
        int *p = &xs.items[0];
        arena_reset(a, 0);
        *p = 2;
}

void list_reset_through(Arena *a)
{
        ints xs;

        array_init(&xs, a);
        array_push(&xs, 1);
        int *p = &xs.items[0];
        arena_reset(xs.arena, 0);
        *p = 2;
}

void list_param(ints *xs)
{
        int *p = &xs->items[0];

        arena_reset(xs->arena, 0);
        *p = 2;
}

void table_reset(Arena *a)
{
        table t;

        table_init(&t, a);
        int *p = table_slot(&t);
        arena_reset(a, 0);
        *p = 1;
}

void list_before_mark(Arena *a)
{
        ints xs;

        array_init(&xs, a);
        array_push(&xs, 1);
        int *p = &xs.items[0];
        size_t m = arena_mark(a);
        arena_reset(a, m);
        *p = 2;
}

void list_other_arena(Arena *a, Arena *b)
{
        ints xs;

        array_init(&xs, a);
        array_push(&xs, 1);
        int *p = &xs.items[0];
        arena_reset(b, 0);
        *p = 2;
}

void list_unknown_arena(ints *xs, Arena *a)
{
        int *p = &xs->items[0];

        arena_reset(a, 0);
        *p = 2;
}

void list_init_on_one_path(Arena *a, Arena *b, int which)
{
        ints xs;

        if (which) {
                array_init(&xs, a);
        } else {
                array_init(&xs, b);
        }

        array_push(&xs, 1);
        int *p = &xs.items[0];
        arena_reset(a, 0);
        *p = 2;
}
