// Jobs that call into the core and can take long (open, save, export, reload): each runs on a
// worker thread while the fiber waits for its messages, so the UI never blocks on the core.
#pragma once
#include "fiber.h"

typedef enum { JOB_OPEN, JOB_SAVEAS, JOB_CSV, JOB_CALLGRIND, JOB_SPEEDSCOPE, JOB_FLAMEGRAPH, JOB_MINIDUMP,
               JOB_COLLAPSE, JOB_OS_FUNCTION, JOB_OS_MODULE, JOB_SESSION } JobKind;

// The path for a WM_APP_JOB_REQ (open, save as, exports); set before posting it. The two OS jobs
// take g_job_name and g_job_flag (views.h) instead. JOB_SESSION: lp is the finished SleepySession,
// whose result is opened; the job frees it.
extern Path g_job_path;

extern volatile int g_job_active;      // a job is running; the capture belongs to its thread
extern volatile int g_job_delay_ms;    // --auto: the worker sleeps this long in each progress call
extern volatile int g_jobs_done;       // jobs finished, whatever the result
extern volatile int g_job_progress;    // progress messages the fiber handled
extern volatile int g_job_ticks;       // heartbeat ticks counted while the last job ran
extern volatile int g_job_result;      // the last job's SleepyErr

// Fiber: waits for the file commands and job requests, runs each job and shows the outcome. A
// capture opened posts WM_APP_OPENED.
Err open_fiber(void *arg);
