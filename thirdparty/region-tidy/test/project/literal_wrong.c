#define IN(region) __attribute__((annotate("region.in." #region)))
#define REGION __attribute__((annotate("region.own")))

struct arena;

void *arena_push(struct arena *arena, unsigned long long bytes,
                 unsigned long long align);

struct arena_temp {
        struct arena *arena IN(owner);
        unsigned long long position;
};

struct arena_temp arena_temp_begin(struct arena *arena);

struct owned {
        struct arena *arena REGION;
        int *value IN(arena);
};

struct persistent {
        int *value IN(context);
};

struct wrapper {
        struct persistent inner;
};

struct holder {
        int *keep;
};

int *opaque(void);

// A literal stores into each field it names, as an assignment does.
void
crosses_owners(struct owned *to, struct owned *from)
{
        *to = (struct owned){
                .arena = to->arena,
                .value = arena_push(from->arena, sizeof(int), _Alignof(int)),
        };
}

void
stays_with_owner(struct owned *owner)
{
        *owner = (struct owned){
                .arena = owner->arena,
                .value = arena_push(owner->arena, sizeof(int), _Alignof(int)),
        };
}

void
unknown_source(struct persistent *to)
{
        *to = (struct persistent){ .value = opaque() };
}

// A nested initializer's fields are the same object's.
void
nested(struct wrapper *to, struct arena *tick IN(tick))
{
        *to = (struct wrapper){
                .inner = { .value = arena_push(tick, sizeof(int), _Alignof(int)) },
        };
}

void
hands_out_scratch(struct holder *h, struct arena *a)
{
        struct arena_temp temp = arena_temp_begin(a);

        *h = (struct holder){ .keep = arena_push(a, sizeof(int), _Alignof(int)) };
}

// A local's goes unchecked, as `v.value = x` does.
int
local(struct arena *tick IN(tick))
{
        struct persistent v = { .value = arena_push(tick, sizeof(int), _Alignof(int)) };

        return *v.value;
}
