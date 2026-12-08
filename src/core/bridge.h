// Between the core's C and its remaining C++: plain types only (never base.h).
#pragma once

#include "sleepyapi.h"

#ifdef __cplusplus
extern "C" {
#endif

// Sets what sleepy_last_error returns on this thread.
void core_error_set(SleepyStr message);

// For the session: the capture deletes its file when it closes.
void capture_own_file(SleepyCapture *capture);

#ifdef __cplusplus
}
#endif
