#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum CoreLogLevel
{
	CORE_LOG_ERROR,
	CORE_LOG_WARNING,
	CORE_LOG_INFO,
};

// The application installs where the core's messages go; without one they go to stderr.
typedef void (*CoreLogSink)(int level, const wchar_t *msg);

void core_set_log_sink(CoreLogSink sink);
void core_log(int level, const wchar_t *fmt, ...);

#ifdef __cplusplus
}
#endif
