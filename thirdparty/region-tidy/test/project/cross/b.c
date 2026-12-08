#include "grown.h"

void (*hook)(struct grown *, struct arena *) = fill_escaping;

void
use(struct grown *g)
{
        fill(g, g->arena);
        fill_escaping(g, g->arena);
}
