#define IN(region) __attribute__((annotate("region.in." #region)))
#define REGION __attribute__((annotate("region.own")))

struct arena;
struct batch;

struct owner {
        struct arena *tick REGION;
        struct arena *scratch REGION;
        struct batch *batch IN(owner.tick);
};

void eve_batch_init(struct batch *batch, struct arena *arena, int arity);

void
wrong(struct owner *owner)
{
        eve_batch_init(owner->batch, owner->scratch, 2);
}
