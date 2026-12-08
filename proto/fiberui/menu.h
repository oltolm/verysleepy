// Native menu bar, accelerators, dark menu bar (undocumented WM_UAH* messages) and dark popups (uxtheme ordinals).
#pragma once
#include "fiber.h"

enum {
    IDM_OPEN = 200, IDM_SAVEAS, IDM_EXP_CSV, IDM_EXP_CALLGRIND, IDM_EXP_SPEEDSCOPE, IDM_EXP_FLAMEGRAPH,
    IDM_RECENT1, IDM_RECENT2, IDM_EXIT, IDM_VIEW_SAMPLES, IDM_VIEW_GRID, IDM_ABOUT_CMD,
    IDM_FIRST = IDM_OPEN, IDM_LAST = IDM_ABOUT_CMD
};

extern HMENU g_menu;
extern HACCEL g_accel;
extern volatile int g_menu_last;    // id of the last command the menu fiber ran, 0 for none
extern volatile int g_menu_count;   // how many commands it ran

// The menu bar (not yet set on a window) and the accelerator table.
Err menu_create(void);
// Popup menus follow the mode (uxtheme ordinals 135, 136, 133); the bar is redrawn.
void menu_theme(int dark);
// WM_UAHDRAWMENU, WM_UAHDRAWMENUITEM, and the line under the bar after WM_NCPAINT / WM_NCACTIVATE.
// Answers (returns 1) only in dark mode; never waits, so common() can call it.
int menu_common(Msg *m);
// Fiber: runs every menu command except About (the idle fiber opens that one).
void menu_fiber(void *arg);
