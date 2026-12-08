#define IN(region) __attribute__((annotate("region.in." #region)))

struct arena;

typedef struct {
        int count;
        int cap;
        struct arena *arena;
        int *items IN(arena);
} ints;

void push_one(ints *list);
int *at(ints *list, int i);
