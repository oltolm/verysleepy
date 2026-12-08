#define IN(region) __attribute__((annotate("region.in." #region)))
#define REGION __attribute__((annotate("region.own")))

struct arena;

void *arena_push(struct arena *arena, unsigned long long bytes,
                 unsigned long long align);

struct owned {
        struct arena *arena REGION;
        int *value IN(arena);
};

struct persistent {
        int *value IN(context);
};

// Filled in a local, then copied out: checked there.
void
crosses_owners(struct owned *to, struct owned *from)
{
        struct owned o;

        o.arena = to->arena;
        o.value = arena_push(from->arena, sizeof(int), _Alignof(int));
        *to = o;
}

// Its own arena goes with it.
void
stays_with_owner(struct owned *to, struct arena *a)
{
        struct owned o = { .arena = a };

        o.value = arena_push(o.arena, sizeof(int), _Alignof(int));
        *to = o;
}

// Through another local, then out.
void
through_local(struct persistent *to, struct arena *tick IN(tick))
{
        struct persistent a = {
                .value = arena_push(tick, sizeof(int), _Alignof(int)),
        };
        struct persistent b = a;

        *to = b;
}

// Returned: a named region is checked there too.
struct persistent
returned(struct arena *tick IN(tick))
{
        struct persistent p;

        p.value = arena_push(tick, sizeof(int), _Alignof(int));
        return p;
}

// Never copied out: nothing to check.
int
kept_local(struct arena *tick IN(tick))
{
        struct persistent p = {
                .value = arena_push(tick, sizeof(int), _Alignof(int)),
        };

        return *p.value;
}
