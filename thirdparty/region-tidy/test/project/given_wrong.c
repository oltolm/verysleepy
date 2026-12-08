#define IN(region) __attribute__((annotate("region.in." #region)))

struct arena;

void *arena_push(struct arena *arena, unsigned long long bytes,
                 unsigned long long align);

struct grown {
        struct arena *arena;
        int *items IN(arena);
};

// Only this file calls it, always with the struct's own arena.
static void
fill(struct grown *g, struct arena *a)
{
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}

void
fill_own(struct grown *g)
{
        fill(g, g->arena);
}

// Given another arena too.
static void
fill_mixed(struct grown *g, struct arena *a)
{
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}

void
mixed(struct grown *g, struct arena *other)
{
        fill_mixed(g, g->arena);
        fill_mixed(g, other);
}

// Its address is taken: callers the file does not show.
static void
fill_escaping(struct grown *g, struct arena *a)
{
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}

void (*hook)(struct grown *, struct arena *) = fill_escaping;

void
escaping(struct grown *g)
{
        fill_escaping(g, g->arena);
}

// Through a call of a call.
static void
fill_deep(struct grown *g, struct arena *a)
{
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}

static void
pass(struct grown *g, struct arena *a)
{
        fill_deep(g, a);
}

void
deep(struct grown *g)
{
        pass(g, g->arena);
}
