#include "table.h"

void table_reset(Arena *a)
{
        table t;

        table_init(&t, a);
        int *p = table_slot(&t);
        arena_reset(a, 0);
        *p = 1;
}
