#define IN(region) __attribute__((annotate("region.in." #region)))

typedef unsigned long size_t;
typedef struct Arena { size_t used; unsigned char *base; } Arena;
typedef struct { Arena *arena; int *slots IN(arena); } table;

void arena_reset(Arena *a, size_t mark);
void table_init(table *t, Arena *a);
int *table_slot(table *t);
