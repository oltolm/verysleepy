// The main window's layout: the dock over the status bar.
#pragma once
#include "dock.h"

extern Dock *g_dock;       // the main window's, holding pages[] with g_averages
extern Dock *g_averages;   // in the Averages page

[[nodiscard]] Err layout_init(void);   // before the main window
[[nodiscard]] Err layout_create(void); // the dock, once the pages exist
void layout(void);
