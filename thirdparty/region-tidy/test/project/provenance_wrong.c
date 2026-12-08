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

int *opaque(void);

// Unknown provenance is an error at a persistent store. A boundary like
// this must declare a return region before its result may be retained.
void
unknown_source(struct persistent *to)
{
        to->value = opaque();
}

// Two values of one type own two different regions. Type-and-field identity
// alone must not make this store look like it stays in one region.
void
crosses_owners(struct owned *to, struct owned *from)
{
        to->value = arena_push(from->arena, sizeof(int), _Alignof(int));
}

void
stays_with_owner(struct owned *owner)
{
        owner->value = arena_push(owner->arena, sizeof(int), _Alignof(int));
}

// Every possible arm must outlive the destination. Looking at the first
// known arm alone would let the tick pointer into persistent state.
void
conditional_source(struct persistent *to,
                   struct arena *context IN(context),
                   struct arena *tick IN(tick), int choose)
{
        to->value = choose ? arena_push(context, sizeof(int), _Alignof(int))
                           : arena_push(tick, sizeof(int), _Alignof(int));
}

// The same rule after provenance has passed through a local and an if.
void
branch_source(struct persistent *to, struct arena *context IN(context),
              struct arena *tick IN(tick), int choose)
{
        int *value;

        if (choose) {
                value = arena_push(context, sizeof(int), _Alignof(int));
        } else {
                value = arena_push(tick, sizeof(int), _Alignof(int));
        }

        to->value = value;
}

// A local that says where it points holds every value given it to that, not
// only its initializer: the tick's memory given a context local is wrong.
void
marked_local(struct persistent *to, struct arena *tick IN(tick))
{
        int *value IN(context);

        value = arena_push(tick, sizeof(int), _Alignof(int));
        to->value = value;
}

// An element of an array field marked with where its pointers point is
// there: kept in persistent state, it is no unknown.
struct listed {
        int *values[2] IN(context);
};

void
marked_element(struct persistent *to, const struct listed *from)
{
        to->value = from->values[1];
}
