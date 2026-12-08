#define IN(region) __attribute__((annotate("region.in." #region)))
#define REGION __attribute__((annotate("region.own")))

struct arena;
struct arena_temp {
        struct arena *arena IN(owner);
        unsigned long long position;
};

struct arena_temp arena_temp_begin(struct arena *arena);
void arena_temp_end(struct arena_temp temp);

struct batch {
        int *rows IN(owner);
};

struct owner {
        struct arena *tick REGION;
        struct arena *work REGION;
        struct batch log IN(tick); // kept the whole tick
};

void read_source(struct owner *owner); // may add to `log`

void
wrong(struct owner *owner)
{
        struct arena_temp temp = arena_temp_begin(owner->tick);

        read_source(owner);
        arena_temp_end(temp);
}

void
right(struct owner *owner)
{
        struct arena_temp temp = arena_temp_begin(owner->work);

        read_source(owner);
        arena_temp_end(temp);
}
