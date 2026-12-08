// The Options dialog: appearance, symbols, sample rate.
#pragma once
#include "fiber.h"

extern volatile int g_options_done;   // --auto: Options dialogs closed, whatever the outcome

// Shows it modal over owner on the calling fiber; OK applies and keeps the settings (they are
// written with the others when the main window closes). ERR_CANCELLED once the fiber is.
[[nodiscard]] Err options_dialog(HWND owner);
