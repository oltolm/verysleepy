// Status bar: two parts (text, and a detail that the progress bar covers while a job runs).
// Dark mode paints it ourselves; light mode is the system's.
#pragma once
#include "fiber.h"

Err status_create(void);
// Dark or light; subclasses and themes the bar and its progress bar.
Err status_theme(int dark);
// Part widths and the progress bar's place, after the bar was moved or resized.
void status_layout(void);
// The text of part 0 (copied).
void status_set(Str text);
// Shown in part 0 instead of that text (menu help); len 0 brings it back.
void status_help(Str text);
// The text of part 1 (copied).
void status_detail(Str text);
// What part 0 shows now (the help text while there is one).
Str status_text(void);
// Shows the progress bar over part 1 (total 0: unknown length) or hides it.
void status_progress(bool show, int done, int total);
