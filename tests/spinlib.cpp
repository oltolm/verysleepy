// A DLL that spinsleep loads during the capture, to test modules loaded after attach.
#include <windows.h>

static volatile unsigned long long sink;

extern "C" __declspec(dllexport) void pluginSpin()
{
	for (int i = 0; i < 1000000; i++)
		sink = sink + 1;
}
