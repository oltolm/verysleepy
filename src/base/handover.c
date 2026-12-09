#include "handover.h"

void handover_init(Handover *h)
{
    h->front = 0;
    h->middle = 1;
    h->back = 2;
}

bool handover_put(Handover *h)
{
    LONG was = InterlockedExchange(&h->middle, h->back | HANDOVER_FRESH);
    h->back = was & 3;
    return !(was & HANDOVER_FRESH);
}

bool handover_take(Handover *h)
{
    if (!(h->middle & HANDOVER_FRESH))   // only the reader clears it, so it stays set until the exchange
        return false;
    h->front = InterlockedExchange(&h->middle, h->front) & 3;
    return true;
}
