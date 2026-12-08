// Inlined calls three deep, templates, overloads, members and a lambda.
#include "dw.h"

volatile int g_seed = 3;

namespace dw {

static inline __attribute__((always_inline)) int leaf(int x)
{
	return x * 7 + g_seed;
}

static inline __attribute__((always_inline)) int middle(int x)
{
	return leaf(x) ^ leaf(x + g_seed);
}

static inline __attribute__((always_inline)) int outer(int x)
{
	int r = middle(x);
	if (r & 1)
		r += middle(r);
	return r;
}

template <typename T> T twice(T v)
{
	return v + v + (T)g_seed;
}

template <typename T> T Box<T>::get() const
{
	return value + (T)g_seed;
}

template <typename T> Box<T> Box<T>::operator+(const Box &other) const
{
	return Box{ value + other.value };
}

template struct Box<int>;
template struct Box<double>;

class Counter {
public:
	static int created;
	explicit Counter(int start) : n(start) { created++; }
	__attribute__((noinline)) int step(int by);
	int total() const { return n; }

private:
	int n;
};

int Counter::created;

int Counter::step(int by)
{
	for (int i = 0; i < by; i++)
		n += outer(i);
	return n;
}

} // namespace dw

extern "C" __attribute__((stdcall)) int dll_entry(void *, unsigned, void *)
{
	return 1;
}

extern "C" int dw_entry(int x)
{
	dw::Counter c(x);
	c.step(g_seed);
	auto mix = [&](int y) __attribute__((noinline)) { return dw::twice(y) + c.total(); };
	dw::Box<int> a{ x }, b{ mix(x) };
	dw::Box<double> d{ (double)x };
	return (a + b).get() + (int)dw::twice(d.get()) + dw::util(x) + dw::util((double)x) + c_helper(x);
}
