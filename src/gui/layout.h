// Clay layout, docking state, and the drag fibers for tabs and the splitter.
#pragma once
#include "fiber.h"

typedef struct {
    int page[NPAGES];
    int n, active;
} Group;

// Slot 0 is left or top, slot 1 right or bottom.
extern Group groups[2];
extern int ngroups;
extern int split_vertical;
extern float split_frac;

// From the last layout, in main-window client coordinates.
extern RECT r_dock, r_splitter, r_group[2], r_tabs[2];

typedef struct {
    int slot, idx;
    POINT start;
} TabPress;

enum { LAYOUT_MAX = 192 };   // capacity to give the Buf for layout_format

void layout_reset(void);                                // the default layout, two groups
Err layout_format(Buf *out);                   // the docking state as a layout string
Err layout_parse(Str s);                                // validates; changes the state only on OK
Err layout_restore(Str s);                              // like layout_parse; on any error the default layout is set

Err layout_init(void);
void layout(void);
void sync_tabs(void);
void layout_show_page(int page);   // to the front of its group, unless the focused page would go
// On the calling fiber, until the button comes up (or Escape, or the fiber is cancelled).
void drag_tab(const TabPress *press);
void drag_splitter(void);
