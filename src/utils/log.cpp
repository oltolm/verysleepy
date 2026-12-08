#include "log.h"
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <vector>

static std::atomic<CoreLogSink> g_sink(nullptr);

void core_set_log_sink(CoreLogSink sink)
{
	g_sink = sink;
}

void core_log(int level, const wchar_t *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	va_list args2;
	va_copy(args2, args);
	int len = _vscwprintf(fmt, args);
	va_end(args);

	std::vector<wchar_t> msg(len > 0 ? len + 1 : 1);
	if (len > 0)
		vswprintf(msg.data(), msg.size(), fmt, args2);
	va_end(args2);

	CoreLogSink sink = g_sink;
	if (sink)
		sink(level, msg.data());
	else
		fwprintf(stderr, L"%ls\n", msg.data());
}
