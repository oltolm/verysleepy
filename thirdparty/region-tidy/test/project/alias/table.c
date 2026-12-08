#include "table.h"

void table_init(table *t, Arena *a) { *t = (table){ .arena = a }; }
int *table_slot(table *t) { return t->slots; }
