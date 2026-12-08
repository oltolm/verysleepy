// A project with its own names: an Arena held by value, a scope struct, a
// scratch that begins into a struct. No marks: the checker suggests them.
typedef struct Arena {
        int used;
} Arena;

void *arena_push(Arena *a, unsigned long size, unsigned long align);

typedef struct {
        Arena *a;
        unsigned long mark;
} ArenaScope;

typedef struct Scratch {
        Arena *arena;
        unsigned long mark;
} Scratch;

int scratch_begin(Arena *const *conflicts, int count, Scratch *out);

struct node {
        struct node *next;
};

struct model {
        Arena arena; // its own region, being held by value
        char *name; // from its own arena
        struct node *head; // from where the model is, and elsewhere
        char *label; // from both
        struct node *tail; // from where the model is
};

struct model *model_new(Arena *a)
{
        struct model *m = arena_push(a, sizeof *m, 8);

        m->name = arena_push(&m->arena, 16, 1);
        m->head = arena_push(a, sizeof *m->head, 8);
        m->label = arena_push(&m->arena, 4, 1);
        m->tail = arena_push(a, sizeof *m->tail, 8);
        return m;
}

void model_relabel(struct model *m, Arena *other)
{
        m->label = arena_push(other, 4, 1);
}

// Held in a, given memory in b.
void model_wrong(Arena *a, Arena *b)
{
        struct model *m = arena_push(a, sizeof *m, 8);

        m->head = arena_push(b, sizeof *m->head, 8);
}

struct holder {
        char *keep;
};

void scoped(struct holder *h, Arena *a)
{
        ArenaScope s = {a, 0};

        h->keep = arena_push(a, 4, 1);
}

// Given its fields by a literal.
struct pair {
        Arena arena;
        char *first; // from its own arena
        struct node *second; // from where the pair is
};

struct pair *pair_new(Arena *a)
{
        struct pair *p = arena_push(a, sizeof *p, 8);

        *p = (struct pair){
                .first = arena_push(&p->arena, 4, 1),
                .second = arena_push(a, sizeof *p->second, 8),
        };
        return p;
}

void scratched(struct holder *h)
{
        Scratch sc = {0};

        scratch_begin(0, 0, &sc);
        h->keep = arena_push(sc.arena, 4, 1);
}

// An arena handle beside what is pushed on it.
struct list {
        int count;
        Arena *arena;
        struct node *items; // from the arena it names
};

void list_init(struct list *l, Arena *a)
{
        l->arena = a;
        l->items = arena_push(a, sizeof *l->items, 8);
}

void list_grow(struct list *l)
{
        l->items = arena_push(l->arena, sizeof *l->items, 8);
}
