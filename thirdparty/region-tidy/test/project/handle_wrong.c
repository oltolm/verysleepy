#define IN(region) __attribute__((annotate("region.in." #region)))

struct arena;

void *arena_push(struct arena *arena, unsigned long long bytes,
                 unsigned long long align);

// Its items are in whichever arena `arena` names.
struct grown {
        struct arena *arena;
        int *items IN(arena);
};

void
from_handle(struct grown *g)
{
        g->items = arena_push(g->arena, sizeof(int), _Alignof(int));
}

void
handed_one(struct grown *g, struct arena *a)
{
        g->arena = a;
        g->items = arena_push(a, sizeof(int), _Alignof(int));
}

void
literal(struct grown *g, struct arena *a)
{
        *g = (struct grown){
                .arena = a,
                .items = arena_push(a, sizeof(int), _Alignof(int)),
        };
}

void
from_elsewhere(struct grown *g, struct arena *other)
{
        g->items = arena_push(other, sizeof(int), _Alignof(int));
}

// Given `a` on one arm only: on the other it still names its own.
void
one_arm(struct grown *g, struct arena *a, int choose)
{
        if (choose) {
                g->arena = a;
        }

        g->items = arena_push(a, sizeof(int), _Alignof(int));
}
