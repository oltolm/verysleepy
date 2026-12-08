// Clay layout of the main window: the dock over the status bar.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define CLAY_IMPLEMENTATION
#include "clay.h"
#pragma GCC diagnostic pop
#include "layout.h"
#include "statusbar.h"
#include "source.h"

Dock *g_dock, *g_averages;
static Clay_Context *frame;

// wx's: Functions beside the details, over Source and Log.
static const DockSpec *const default_layout =
    STACKED(0.67f, BESIDE(0.67f, TABS(PAGE_FUNCTIONS), TABS(PAGE_AVERAGES, PAGE_CALLSTACKS, PAGE_FILTERS)),
            TABS(PAGE_SOURCE, PAGE_LOG));
// wx's Averages before ef4d314: its three centre panes stacked.
static const DockSpec *const averages_layout =
    STACKED(0.33f, TABS(PAGE_CALLERS), STACKED(0.50f, TABS(PAGE_CALLEES), TABS(PAGE_SAMPLES)));

static void clay_error(Clay_ErrorData e)
{
    out_printf("clay: %.*s", (int)e.errorText.length, e.errorText.chars);
}

Err layout_init(void)
{
    Clay_SetMaxElementCount(64);
    uint32_t need = Clay_MinMemorySize();
    void *mem = VirtualAlloc(NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem)
        return ERR_WIN32;
    frame = Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(need, mem), (Clay_Dimensions){ 800, 560 },
                            (Clay_ErrorHandler){ clay_error, NULL });
    return frame ? OK : ERR_WIN32;
}

Err layout_create(void)
{
    Err e = dock_create(g_main, pages, NPAGES, default_layout, layout, &g_dock);
    return e == OK ? dock_nest(g_dock, PAGE_AVERAGES, averages_layout, &g_averages) : e;
}

static RECT rect_of(Clay_ElementId id)
{
    Clay_BoundingBox b = Clay_GetElementData(id).boundingBox;
    return (RECT){ (LONG)b.x, (LONG)b.y, (LONG)(b.x + b.width), (LONG)(b.y + b.height) };
}

// The whole layout is declared again from state; native windows follow it.
void layout(void)
{
    if (!g_ready)
        return;
    RECT rc;
    GetClientRect(g_main, &rc);
    Clay_SetCurrentContext(frame);
    Clay_SetLayoutDimensions((Clay_Dimensions){ (float)rc.right, (float)rc.bottom });
    Clay_BeginLayout();
    CLAY({ .id = CLAY_ID("root"),
           .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM,
                       .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {
        CLAY({ .id = CLAY_ID("dock"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {}
        CLAY({ .id = CLAY_ID("status"),
               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(S(24)) } } }) {}
    }
    Clay_EndLayout();
    RECT dock = rect_of(CLAY_ID("dock")), status = rect_of(CLAY_ID("status"));
    SetWindowPos(g_status, NULL, status.left, status.top, status.right - status.left, status.bottom - status.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    dock_place(g_dock, dock);
    source_layout();
    status_layout();
}
