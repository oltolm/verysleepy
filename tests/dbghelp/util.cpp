// A second C++ unit: overloads, an anonymous namespace, an inline from another file.
#include "dw.h"
#include "inl.h"

namespace {

__attribute__((noinline)) int hidden(int x)
{
	return shared_inline(x) * 5;
}

} // namespace

namespace dw {

int util(int x)
{
	return hidden(x) + shared_inline(x + 1);
}

int util(double x)
{
	return (int)(x * 1.5) + hidden((int)x);
}

} // namespace dw

extern "C" int dw_util(int x)
{
	return dw::util(x) - dw::util(x * 0.5);
}
