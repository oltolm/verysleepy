#define IN(region) __attribute__((annotate("region.in." #region)))
#define REGION __attribute__((annotate("region.own")))

struct arena;

void *arena_push(struct arena *arena, unsigned long long bytes,
                 unsigned long long align);

// The context under another name: its arena is the context's region.
struct world {
        struct arena *arena REGION;
        struct arena *tick REGION;
        int *kept IN(context);
};

void
keep_context(struct world *w)
{
        w->kept = arena_push(w->arena, sizeof(int), _Alignof(int));
}

void
keep_tick(struct world *w)
{
        w->kept = arena_push(w->tick, sizeof(int), _Alignof(int));
}
