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

extern TabPress g_press;

enum { LAYOUT_MAX = 128 };
typedef struct { int len; wchar_t chars[LAYOUT_MAX]; } LayoutBuf;
typedef struct { wchar_t chars[MAX_PATH]; } Path;

void layout_reset(void);                                // the default layout: one group with every page
Err layout_format(LayoutBuf *out);                      // the docking state as a layout string
Err layout_parse(Str s);                                // validates; changes the state only on OK
Err layout_path(Path *out, const wchar_t *name);        // a file next to the exe
Err layout_save(const Path *p);
Err layout_restore(const Path *p);                      // on any error the default layout is set

Err layout_init(void);
void layout(void);
void sync_tabs(void);
void drag_tab(void *arg);
void drag_splitter(void *arg);
