// The GUI's base: the shared one (src/base) and the window, GDI and shell headers, with
// scope-bound GDI and menu resources.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <shellapi.h>
#include <shlobj.h>
#include "../base/base.h"   // last: it poisons the C runtime's strings and heap

typedef struct { HDC dc; HGDIOBJ old; } Selected;    // an object selected into dc; old is put back
typedef struct { HWND hwnd; PAINTSTRUCT ps; } Paint;  // hwnd is NULL until BeginPaint ran
typedef struct { HWND hwnd; HDC dc; } WindowDC;

static inline void defer_delete_dc(HDC *p) { if (*p) DeleteDC(*p); }
static inline void defer_delete_object(void *p) { if (*(HGDIOBJ *)p) DeleteObject(*(HGDIOBJ *)p); }
static inline void defer_deselect(Selected *p) { if (p->old) SelectObject(p->dc, p->old); }
static inline void defer_end_paint(Paint *p) { if (p->hwnd) EndPaint(p->hwnd, &p->ps); }
static inline void defer_release_dc(WindowDC *p) { if (p->dc) ReleaseDC(p->hwnd, p->dc); }
static inline void defer_destroy_menu(HMENU *p) { if (*p) DestroyMenu(*p); }
static inline void defer_co_free(void *p) { CoTaskMemFree(*(void **)p); }