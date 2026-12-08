// The test modules' units share these. Nothing here runs: dbghelptest only reads the modules.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

extern volatile int g_seed;

__declspec(dllexport) int dw_entry(int x);
__declspec(dllexport) int dw_c_sum(int n);
__declspec(dllexport) int dw_util(int x);
int c_helper(int x);

#ifdef __cplusplus
}

namespace dw {
int util(int x);
int util(double x);

template <typename T> struct Box {
	T value;
	T get() const;
	Box operator+(const Box &other) const;
};
}
#endif
