// The capture flow: the process and thread picker, the launch dialog and the capture window.
#pragma once
#include "fiber.h"

extern volatile int g_picker_refreshes;   // --auto: refreshes the picker finished
extern volatile int g_sessions_done;      // --auto: capture windows closed, whatever the outcome
extern volatile int g_session_state;      // --auto: the last SleepyState the capture window saw

// Fiber: on WM_APP_PICKER or File > Attach shows the picker, on File > Launch the launch dialog,
// then the capture asked for; one that fails or is aborted shows the same dialog again, a finished
// one is opened by open.c (JOB_SESSION). Tools > Options shows the options.
Err profile_fiber(void *arg);
