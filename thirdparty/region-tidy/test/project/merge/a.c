#include "shared.h"

void a(struct shared *s)
{
        s->name = arena_push(&s->arena, 4, 1);
        s->label = arena_push(&s->arena, 4, 1);
}
