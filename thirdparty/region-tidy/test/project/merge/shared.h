typedef struct Arena {
        int used;
} Arena;

void *arena_push(Arena *a, unsigned long size, unsigned long align);

struct shared {
        Arena arena;
        char *name; // its own arena, in both files
        char *label; // its own arena in one, its holder's in the other
};
