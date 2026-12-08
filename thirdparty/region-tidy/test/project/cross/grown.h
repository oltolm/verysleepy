#define IN(region) __attribute__((annotate("region.in." #region)))

struct arena;

void *arena_push(struct arena *arena, unsigned long long bytes,
                 unsigned long long align);

struct grown {
        struct arena *arena;
        int *items IN(arena);
};

void fill(struct grown *, struct arena *);
void fill_escaping(struct grown *g, struct arena *a);
