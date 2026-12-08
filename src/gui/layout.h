// Clay layout, docking state, and the drag fibers for tabs and the splitters.
#pragma once
#include "fiber.h"

typedef struct {
    int page[NPAGES];
    int n, active;
} Group;

// The dock is a tree: a leaf shows a tab group, a split shows its two nodes side by side or
// stacked, with a splitter between; the first takes frac of the length (0.10-0.90).
typedef struct {
    int group;          // a leaf: groups[group]; -1 for a split
    int vertical;       // a split: stacked rather than side by side
    float frac;
    int first, second;  // a split: its nodes
} Node;

enum { MAX_NODES = 2 * MAX_GROUPS - 1 };

// groups[0..ngroups) and nodes[0..nnodes) are in use; g_tabs[i] shows groups[i].
extern Group groups[MAX_GROUPS];
extern int ngroups;
extern Node nodes[MAX_NODES];
extern int nnodes, root;

// From the last layout, in main-window client coordinates; a leaf's r_node and r_splitter are empty.
extern RECT r_dock, r_node[MAX_NODES], r_splitter[MAX_NODES], r_group[MAX_GROUPS], r_tabs[MAX_GROUPS];

typedef struct {
    int slot, idx;
    POINT start;
} TabPress;

enum { LAYOUT_MAX = 192 };   // capacity to give the Buf for layout_format

void layout_reset(void);                                // the default layout, wx's: Functions | the details, over Source and Log
Err layout_format(Buf *out);                   // the docking state as a layout string
Err layout_parse(Str s);                                // validates; changes the state only on OK
Err layout_restore(Str s);                              // like layout_parse; on any error the default layout is set

Err layout_init(void);
void layout(void);
void sync_tabs(void);
void layout_show_page(int page);   // to the front of its group, unless the focused page would go
int layout_order(int order[MAX_GROUPS]);       // the groups as the dock shows them, left to right and top to bottom; returns ngroups
int splitter_at(POINT p);                      // the split whose splitter is at p, or -1
int split_around(int group, int vertical);     // the nearest split holding the group that splits that way, or -1
// On the calling fiber, until the button comes up (or Escape, or the fiber is cancelled).
void drag_tab(const TabPress *press);
void drag_splitter(int split);
