// --auto: the scripted scenario that runs on a second thread.
#pragma once
#include "app.h"

extern HANDLE g_sync;   // set by the UI thread on WM_APP_SYNC
extern volatile int g_synth_mods;   // KM_* modifiers the pump uses instead of the keyboard state

DWORD WINAPI autopilot(void *arg);
