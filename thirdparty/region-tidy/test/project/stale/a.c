#include "list.h"

void *grow(struct arena *a, void *items, int count, int *cap, int need,
           unsigned long size);

void push_one(ints *list)
{
        if (list->count == list->cap) {
                list->items = grow(list->arena, list->items, list->count,
                                   &list->cap, list->count + 1, sizeof(int));
        }

        list->items[list->count++] = 1;
}

int *at(ints *list, int i)
{
        return list->items + i;
}
