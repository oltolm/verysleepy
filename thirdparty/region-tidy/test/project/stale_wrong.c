#define IN(region) __attribute__((annotate("region.in." #region)))

struct arena;

void *grow(struct arena *a, void *items, int count, int *cap, int need,
           unsigned long size);

#define ARRAY(T) struct { int count; int cap; struct arena *arena; T *items IN(arena); }
#define array_push(arr, v) ({ __auto_type q_ = (arr); \
        if (q_->count == q_->cap) { int c_ = q_->cap; \
            q_->items = grow(q_->arena, q_->items, q_->count, &c_, q_->count + 1, sizeof *q_->items); \
            q_->cap = c_; } \
        q_->items[q_->count++] = (v); 0; })

typedef ARRAY(int) ints;

void kept_across_push(ints *list)
{
        int *first = &list->items[0];

        array_push(list, 1);
        *first = 2;
}

void taken_again(ints *list)
{
        int *first = &list->items[0];

        array_push(list, 1);
        first = &list->items[0];
        *first = 2;
}

void other_list(ints *a, ints *b)
{
        int *first = &a->items[0];

        array_push(b, 1);
        *first = 2;
}

void local_list(struct arena *arena)
{
        ints list = {0, 0, arena, 0};

        array_push(&list, 1);

        int *top = &list.items[list.count - 1];

        array_push(&list, 2);
        *top = 3;
}

// What a function does, learned from its body.
static void add(ints *list, int v)
{
        array_push(list, v);
}

static int *slot(ints *list, int i)
{
        return &list->items[i];
}

static void slot_out(ints *list, int i, int **out)
{
        *out = list->items + i;
}

void through_call(ints *list)
{
        int *first = list->items;

        add(list, 1);
        first[0] = 2;
}

void returned(ints *list)
{
        int *s = slot(list, 0);

        add(list, 1);
        *s = 1;
}

void written_out(ints *list)
{
        int *s;

        slot_out(list, 0, &s);
        add(list, 1);
        *s = 1;
}

void on_one_path(ints *list, int c)
{
        int *first = &list->items[0];

        if (c) {
                array_push(list, 1);
        }

        *first = 2;
}

// An unmarked pointer field is not storage: assigning it moves nothing.
struct link {
        struct link *next;
};

void unlinked(struct link *l)
{
        struct link *next = l->next;

        l->next = 0;
        next->next = 0;
}
