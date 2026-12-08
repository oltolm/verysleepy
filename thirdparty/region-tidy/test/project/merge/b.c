#include "shared.h"

struct shared *b(Arena *other)
{
        struct shared *s = arena_push(other, sizeof *s, 8);

        s->name = arena_push(&s->arena, 4, 1);
        s->label = arena_push(other, 4, 1);
        return s;
}
