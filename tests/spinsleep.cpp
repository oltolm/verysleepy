// Profiling target for the capture tests: one named thread per kind of load.
#include <windows.h>

static volatile unsigned long long sink;

static DWORD WINAPI spin(void *)
{
	SetThreadDescription(GetCurrentThread(), L"spin");
	for (;;)
		sink = sink + 1;
}

static DWORD WINAPI spinUnnamed(void *)
{
	for (;;)
		sink = sink + 1;
}

// Runs about half the time: 20 ms of work, then 20 ms of sleep.
static DWORD WINAPI half(void *)
{
	SetThreadDescription(GetCurrentThread(), L"half");
	for (;;)
	{
		ULONGLONG start = GetTickCount64();
		while (GetTickCount64() - start < 20)
			sink = sink + 1;
		Sleep(20);
	}
}

// Wakes often but does no work.
static DWORD WINAPI sleep1(void *)
{
	SetThreadDescription(GetCurrentThread(), L"sleep1");
	for (;;)
		Sleep(1);
}

static DWORD WINAPI blocked(void *)
{
	SetThreadDescription(GetCurrentThread(), L"blocked");
	HANDLE never = CreateEventW(NULL, TRUE, FALSE, NULL);
	WaitForSingleObject(never, INFINITE);
	return 0;
}

#ifdef _MSC_VER
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

// Stays on the stack below pluginSpin, so the tests can see the walk get past the DLL.
static NOINLINE void callPlugin(void (*pluginSpin)())
{
	for (;;)
		pluginSpin();
}

// Loads spinlib.dll when it starts, which is during the capture. Names itself only
// after the profiler has picked it up, as threads that name themselves usually do.
static DWORD WINAPI plugin(void *)
{
	HMODULE lib = LoadLibraryW(L"spinlib.dll");
	Sleep(50);
	SetThreadDescription(GetCurrentThread(), L"plugin");
	auto pluginSpin = lib ? (void (*)())(void *)GetProcAddress(lib, "pluginSpin") : NULL;
	if (pluginSpin)
		callPlugin(pluginSpin);
	return 1;
}

int main(int argc, char **argv)
{
	// "exit": quit at once, for captures of a target that is gone before sampling.
	if (argc > 1 && lstrcmpA(argv[1], "exit") == 0)
		return 0;

	SetThreadDescription(GetCurrentThread(), L"main");
	CreateThread(NULL, 0, spin, NULL, 0, NULL);
	CreateThread(NULL, 0, half, NULL, 0, NULL);
	CreateThread(NULL, 0, sleep1, NULL, 0, NULL);
	CreateThread(NULL, 0, blocked, NULL, 0, NULL);

	// A busy thread started during the capture, named before it first runs.
	Sleep(1000);
	HANDLE late = CreateThread(NULL, 0, spinUnnamed, NULL, CREATE_SUSPENDED, NULL);
	SetThreadDescription(late, L"late");
	ResumeThread(late);

	Sleep(1000);
	CreateThread(NULL, 0, plugin, NULL, 0, NULL);

	Sleep(INFINITE);
}
