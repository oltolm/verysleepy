// Source view: a Scintilla window (static build) with a read-only C file, the C++ lexer,
// line numbers, per-line sample counts in a right-aligned text margin and hot-line markers.
#pragma once
#include "layout.h"
#include "Scintilla.h"
#include "SciLexer.h"
#include "Lexilla.h"

extern volatile int g_source_notes;   // notifications Scintilla sent to the parent so far

// Counts from these get a background marker: marker 0 from HOT1, marker 1 (hotter) from HOT2.
enum { HOT1 = 4000, HOT2 = 4700 };

// Registers the class (once) and creates the window as a child of parent. Used from the UI thread only.
Err source_create(HWND parent, int id, HWND *out);
// Replaces the text with the file's, sets the lexer, the sample counts and the markers, then makes it read-only.
Err source_load(const Path *file);
// Colours, font, margins and scrollbar theme for dark or light.
void source_theme(int dark);
// Shows the 1-based line centred and puts the caret on it.
void source_goto(int line);
// The fake per-line sample count, 0 for a blank margin.
int source_fake_count(int line);
// WM_NOTIFY and WM_COMMAND from the view, and WM_APP_GOTO. Answers synchronously, never waits.
int source_common(Msg *m);
