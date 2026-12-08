#include "grown.h"

// Called from b.c only, always with the struct's own arena.
void
fill(struct grown *g, struct arena *a)
{
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}

// b.c takes its address: callers it does not show.
void
fill_escaping(struct grown *g, struct arena *a)
{
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}
