// The capture flow: the process and thread picker, the launch dialog and the capture window.
#pragma once
#include "fiber.h"

extern volatile int g_picker_refreshes;   // --auto: refreshes the picker finished
extern volatile int g_sessions_done;      // --auto: capture windows closed, whatever the outcome
extern volatile int g_session_state;      // --auto: the last SleepyState the capture window saw

// Fiber: on WM_APP_PICKER shows the picker, then the capture it asks for; a capture that fails or
// is aborted shows the picker again, a finished one is opened by open.c (JOB_SESSION).
Err profile_fiber(void *arg);
