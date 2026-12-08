// Inlined from a header: its lines belong to this file, not the caller's.
#pragma once

static inline __attribute__((always_inline)) int shared_inline(int x)
{
	int r = 0;
	for (int i = 0; i < x; i++)
		r += i ^ g_seed;
	return r;
}
