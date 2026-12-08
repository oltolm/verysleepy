// A C unit: plain names, a static function, the header's inline.
#include "dw.h"
#include "inl.h"

static __attribute__((noinline)) int c_static(int x)
{
	return x * x - g_seed;
}

int c_helper(int x)
{
	return c_static(x) + shared_inline(x);
}

int dw_c_sum(int n)
{
	int s = 0;
	for (int i = 0; i < n; i++)
		s += c_helper(i);
	return s;
}
