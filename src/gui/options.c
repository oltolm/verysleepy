// The Options dialog, as wx's: appearance, the symbol search path, symbol server and cache,
// MinGW DbgHelp engine, minidump, sample rate.
#include "options.h"
#include "dialogs.h"
#include "settings.h"
#include "cmdline.h"
#include "filedlg.h"
#include "logview.h"
#include "theme.h"

volatile int g_options_done;

static inline void defer_dialog(Dialog *d) { if (d->hwnd) dialog_close(d); }
static inline void defer_count(volatile int **n) { (**n)++; }

typedef ARRAY(Str) Strs;

static const UiColumn path_columns[] = { { STR_INIT(L"Directory"), 0, false } };

static void path_cell(void *ctx, int row, int col, Buf *out)
{
    (void)col;
    Strs *paths = ctx;
    if (row < paths->count)
        buf_put(out, paths->items[row]);
}

Err options_dialog(HWND owner)
{
    volatile int *done DEFER(defer_count) = &g_options_done;
    (void)done;
    Arena arena DEFER(defer_arena_release) = { 0 };
    if (arena_init(&arena, 1 << 20) != OK)
        return ERR_FULL;
    Dialog d DEFER(defer_dialog) = { 0 };
    Err e = dialog_open(owner, STR(L"Options"), 520, 560, true, &d);
    if (e != OK)
        return e;

    // The dialog's copy of the settings in effect. As wx's: what the command line gave is shown
    // disabled, and OK keeps it for this run and saves only the rest.
    Settings cur;
    settings_effective(&g_settings, &cur);
    unsigned given = g_cmdline.over.given;
    Strs paths;
    array_init(&paths, &arena);
    for (Str rest = cur.search_path; rest.len;) {
        int at = str_find_char(rest, L';');
        Str one = str_trim(str_sub(rest, 0, at < 0 ? rest.len : at));
        rest = at < 0 ? STR(L"") : str_sub(rest, at + 1, -1);
        if (one.len && array_push(&paths, one) != OK)
            return ERR_FULL;
    }
    int appearance = cur.appearance, throttle = cur.throttle;
    bool use_server = cur.use_server, use_wine = cur.use_wine, minidump = cur.save_minidump >= 0;
    BUF(cache, PATH_CAP);
    BUF(server, 1024);
    BUF(seconds, 12);
    buf_put(&cache, cur.cache);
    buf_put(&server, cur.server);
    buf_printf(&seconds, "%d", minidump ? cur.save_minidump : 0);
    BUF(status, 256);
    int sel = paths.count ? 0 : -1;
    const UiId id_paths = ui_id(STR(L"paths"));

    static const FileDialog pick_dir = { FD_FOLDER, STR_INIT(L"Select a directory"), STR_INIT(L""), STR_INIT(L""),
                                         STR_INIT(L""), STR_INIT(L""), false };
    const Want wants[] = { { d.hwnd, WM_CLOSE, WM_CLOSE, 0 }, { d.hwnd, WM_COMMAND, WM_COMMAND, IDOK } };
    UiPane *p = d.pane;
    for (;;) {
        ui_begin(p);
        ui_row(p, UI_FIT, UI_PAD);
        ui_label(p, ui_id(STR(L"appearance")), STR(L"Appearance:"));
        if (ui_radio(p, ui_id(STR(L"light")), STR(L"Light"), appearance == APPEAR_LIGHT))
            appearance = APPEAR_LIGHT;
        if (ui_radio(p, ui_id(STR(L"dark")), STR(L"Dark"), appearance == APPEAR_DARK))
            appearance = APPEAR_DARK;
        if (ui_radio(p, ui_id(STR(L"system")), STR(L"System"), appearance == APPEAR_SYSTEM))
            appearance = APPEAR_SYSTEM;

        ui_row(p, UI_FIT, UI_PAD);
        ui_label(p, ui_id(STR(L"search label")), STR(L"Symbol search path:"));
        ui_row(p, UI_GROW, UI_PAD);
        ui_enabled(p, !(given & OV_SEARCH_PATH));
        UiListEvent le = ui_list(p, id_paths, &(UiList){
            .name = STR(L"Symbol search path"), .ncolumns = COUNTOF(path_columns), .columns = path_columns,
            .rows = paths.count, .select = sel, .reveal = sel, .sort_col = -1,
            .cell = path_cell, .ctx = &paths });
        if (le.selected >= 0)
            sel = le.selected;
        ui_stack_begin(p, UI_FIT);   // as wx's: the buttons beside the list
        ui_enabled(p, !(given & OV_SEARCH_PATH));
        ui_tip(p, STR(L"Browse for a directory to add"));
        ui_icon(p, PNG_ADD, true);
        bool add = ui_button(p, ui_id(STR(L"add")), STR(L"Add..."));
        ui_enabled(p, !(given & OV_SEARCH_PATH) && sel >= 0);
        ui_tip(p, STR(L"Remove selected directory"));
        ui_icon(p, PNG_REMOVE, true);
        bool remove = ui_button(p, ui_id(STR(L"remove")), STR(L"Remove"));
        ui_enabled(p, !(given & OV_SEARCH_PATH) && sel > 0);
        ui_tip(p, STR(L"Move selected directory up"));
        ui_icon(p, PNG_UP, true);
        bool up = ui_button(p, ui_id(STR(L"up")), STR(L"Move Up"));
        ui_enabled(p, !(given & OV_SEARCH_PATH) && sel >= 0 && sel < paths.count - 1);
        ui_tip(p, STR(L"Move selected directory down"));
        ui_icon(p, PNG_DOWN, true);
        bool down = ui_button(p, ui_id(STR(L"down")), STR(L"Move Down"));
        ui_stack_end(p);
        ui_enabled(p, true);

        ui_row(p, UI_FIT, UI_PAD);
        ui_enabled(p, !(given & OV_USE_SERVER));
        ui_check(p, ui_id(STR(L"use server")), STR(L"Use symbol server"), &use_server);
        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_PX(150));
        ui_label(p, ui_id(STR(L"cache label")), STR(L"Local cache directory:"));
        ui_enabled(p, use_server && !(given & OV_CACHE));
        ui_edit(p, ui_id(STR(L"cache")), &cache, STR(L"Local cache directory"), STR(L""));
        ui_width(p, UI_PX(28));
        bool pick_cache = ui_button(p, ui_id(STR(L"pick cache")), STR(L"..."));
        ui_enabled(p, true);
        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_PX(150));
        ui_label(p, ui_id(STR(L"server label")), STR(L"Symbol server location:"));
        ui_enabled(p, use_server && !(given & OV_SERVER));
        ui_edit(p, ui_id(STR(L"server")), &server, STR(L"Symbol server location"), STR(L""));
        ui_enabled(p, true);

        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_PX(150));
        ui_label(p, ui_id(STR(L"engine")), STR(L"MinGW DbgHelp engine:"));
        ui_enabled(p, !(given & OV_USE_WINE));
        ui_tip(p, STR(L"Use Wine's DbgHelp implementation for MinGW symbols (dbghelpw.dll)."));
        if (ui_radio(p, ui_id(STR(L"wine")), STR(L"Wine"), use_wine))
            use_wine = true;
        ui_tip(p, STR(L"Use Dr. MinGW's DbgHelp implementation for MinGW symbols (dbghelpdr.dll)."));
        if (ui_radio(p, ui_id(STR(L"drmingw")), STR(L"Dr. MinGW"), !use_wine))
            use_wine = false;
        ui_row(p, UI_FIT, UI_PAD);
        ui_enabled(p, !(given & OV_MINIDUMP));
        ui_tip(p, STR(L"Include a minidump in saved profiling results.\n"
                      L"This enables the \"Load symbols from minidump\" option,\n"
                      L"which allows profiling an application on a user machine without symbols,\n"
                      L"then examining the profile results on a developer machine with symbols."));
        ui_check(p, ui_id(STR(L"minidump")), STR(L"Save minidump after"), &minidump);
        ui_enabled(p, minidump && !(given & OV_MINIDUMP));
        ui_width(p, UI_PX(50));
        ui_tip(p, STR(L"Saving a minidump at the very start of a profiling session\n"
                      L"may not work as expected, as not all DLLs may be loaded yet.\n"
                      L"You can set a delay after which a minidump will be saved."));
        ui_edit(p, ui_id(STR(L"minidump seconds")), &seconds, STR(L"Seconds before the minidump"), STR(L""));
        ui_enabled(p, true);
        ui_label(p, ui_id(STR(L"seconds")), STR(L"seconds"));

        ui_row(p, UI_FIT, UI_PAD);
        ui_label(p, ui_id(STR(L"throttle label")),
                 STR(L"Sample rate: higher values are more accurate, lower ones cost the target less."));
        ui_row(p, UI_FIT, UI_PAD);
        ui_enabled(p, !(given & OV_THROTTLE));
        ui_slider(p, ui_id(STR(L"throttle")), &throttle, 1, 100, STR(L"Sample rate"));
        ui_enabled(p, true);
        BUF(value, 8);
        buf_printf(&value, "%d", throttle);
        ui_width(p, UI_PX(30));
        ui_label(p, ui_id(STR(L"throttle value")), buf_str(&value));

        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_GROW);
        ui_label(p, ui_id(STR(L"status")), buf_str(&status));
        ui_default(p);
        bool ok = ui_button(p, ui_id(STR(L"ok")), STR(L"OK"));
        bool cancel = ui_button(p, ui_id(STR(L"cancel")), STR(L"Cancel"));
        ui_end(p);

        if (add || pick_cache) {
            Path path;
            Err fe = filedlg_run(d.hwnd, &pick_dir, &path);
            Str copy;
            if (fe == OK && add && str_copy(&arena, path_str(&path), &copy) == OK && array_push(&paths, copy) == OK) {
                sel = paths.count - 1;
                ui_list_reselect(p, id_paths);
            } else if (fe == OK && pick_cache) {
                buf_clear(&cache);
                buf_put(&cache, path_str(&path));
            } else if (fe != OK && fe != ERR_CANCELLED) {
                log_line(STR(L"the folder dialog failed"));
            }
            ui_redraw(p);
        }
        if (remove && sel >= 0 && sel < paths.count) {
            array_remove(&paths, sel);
            sel = sel < paths.count ? sel : paths.count - 1;
            ui_list_reselect(p, id_paths);
            ui_redraw(p);
        }
        if ((up && sel > 0) || (down && sel >= 0 && sel < paths.count - 1)) {
            int other = up ? sel - 1 : sel + 1;
            Str t = paths.items[sel];
            paths.items[sel] = paths.items[other];
            paths.items[other] = t;
            sel = other;
            ui_list_reselect(p, id_paths);
            ui_redraw(p);
        }

        Msg *m = NULL;
        if (!ok && !cancel && ui_next(p, WANTS(wants), &m) != OK)
            return ERR_CANCELLED;
        if (cancel || (m && m->msg == WM_CLOSE))
            return OK;
        if (!ok && !m)
            continue;

        // OK (or Enter): check, then hand over and apply.
        int delay = -1;
        if (minidump && (str_to_int(str_trim(buf_str(&seconds)), &delay) != OK || delay < 0)) {
            buf_clear(&status);
            buf_put(&status, STR(L"The minidump delay must be a whole number of seconds."));
            ui_redraw(p);
            continue;
        }
        BUF(joined, 8192);   // cut when too long
        for (int i = 0; i < paths.count; i++) {
            if (i)
                buf_putc(&joined, L';');
            buf_put(&joined, paths.items[i]);
        }
        if (joined.over) {
            buf_clear(&status);
            buf_put(&status, STR(L"The symbol search path is too long."));
            ui_redraw(p);
            continue;
        }
        // As wx: an overridden use-server leaves the cache and the server unsaved too.
        Settings s = g_settings;
        bool server_free = !(given & OV_USE_SERVER);
        if ((!(given & OV_SEARCH_PATH) && str_copy(&g_settings_arena, buf_str(&joined), &s.search_path) != OK) ||
            (server_free && !(given & OV_CACHE) &&
             str_copy(&g_settings_arena, str_trim(buf_str(&cache)), &s.cache) != OK) ||
            (server_free && !(given & OV_SERVER) &&
             str_copy(&g_settings_arena, str_trim(buf_str(&server)), &s.server) != OK))
            return ERR_FULL;
        if (server_free)
            s.use_server = use_server;
        if (!(given & OV_USE_WINE))
            s.use_wine = use_wine;
        if (!(given & OV_MINIDUMP))
            s.save_minidump = minidump ? delay : -1;
        if (!(given & OV_THROTTLE))
            s.throttle = throttle < 1 ? 1 : throttle > 100 ? 100 : throttle;
        s.appearance = appearance;
        g_settings = s;
        if (settings_apply(&g_settings) != OK)
            log_line(sleepy_last_error());
        if (!g_mode_cmdline) {
            g_mode_forced = appearance != APPEAR_SYSTEM;
            int dark = appearance == APPEAR_DARK ? 1 : appearance == APPEAR_LIGHT ? 0 : theme_system_dark();
            if (dark != g_dark && theme_apply(dark) != OK)
                log_line(STR(L"the theme switch failed"));
        }
        return OK;
    }
}
