// Source view on Scintilla + Lexilla (linked statically): a read-only window with the focused
// function's file, the C++ lexer, line numbers, the per-line sample counts in a right-aligned
// text margin and background markers on the hot lines. The file is read on a worker thread.
// Everything here runs on the UI thread, by the direct function.
#pragma once
#include "fiber.h"

extern volatile int g_source_applied;   // loads (or reuses of the loaded text) shown so far; --auto waits on it

// Registers the class (once) and creates the window as a hidden child of parent, saying
// "Select a procedure from the list above.".
Err source_create(HWND parent, int id, HWND *out);
// Colours, font, margins and scrollbar theme for dark or light.
void source_theme(int dark);
// The margin widths again, for a new DPI.
void source_dpi(void);
// Shows the function's file at its line, with the counts of the open capture. Returns at once;
// the text arrives from the worker, and a newer call makes an older answer obsolete.
void source_show(const SleepyFunction *f);
// "Select a procedure from the list above.", for no focused function.
void source_reset(void);
// The pages were placed: centres the line that was waiting for a window with a size.
void source_layout(void);
// WM_NOTIFY and WM_COMMAND from the view, and the worker's answer. Never waits.
int source_common(Msg *m);
