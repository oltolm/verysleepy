#include "list.h"

// What push_one and at do, a.c's run wrote.
void across(ints *list)
{
        int *first = at(list, 0);

        push_one(list);
        *first = 2;
}
