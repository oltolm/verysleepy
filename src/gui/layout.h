// The main window's layout: the dock over the status bar.
#pragma once
#include "dock.h"

extern Dock *g_dock;   // the main window's: pages[]

[[nodiscard]] Err layout_init(void);   // before the main window
[[nodiscard]] Err layout_create(void); // the dock, once the pages exist
void layout(void);
