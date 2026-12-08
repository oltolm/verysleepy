// Settings and recent files in the registry, under the key and value names the wx GUI's wxConfig
// uses (HKCU\Software\<vendor>\<app>), so what the user set carries over. Under --auto a separate
// test key is used instead.
#pragma once
#include "layout.h"

enum { MAX_RECENT = 9, APPEAR_LIGHT = 0, APPEAR_DARK = 1, APPEAR_SYSTEM = 2 };
// The lists whose column widths and order are kept.
enum { COLS_FUNCTIONS, COLS_CALLERS, COLS_CALLEES, COLS_STACK, COLS_TFILTER, COLS_SAMPLES, COLS_PROCESSES, COLS_THREADS,
       NCOLS, COLS_CAP = 256 };

typedef struct {
    // Symbols and capture (same names and types as wx writes).
    Str search_path, server, cache;   // in g_settings_arena, or literals
    int use_server, use_wine, appearance, save_minidump, throttle;
    // View and window.
    int collapse_os;
    int maximized, x, y, w, h;        // w == 0: no placement saved
    Str layout;                       // len 0: none saved (our own value, not wx's MainWinLayout)
    Str layout_averages;              // the Averages page's; len 0: none saved
    // NCOLS lists' column widths and order (ui.h's UiList.column_state), our own values; from
    // settings_defaults, NULL if that ran out of memory. A copy of the Settings shares them.
    Buf *columns;
    // The picker and the launch dialog: the last process profiled, command and directory launched.
    Str prev_process, prev_launch_path, prev_launch_cwd;
    int nrecent;
    Path recent[MAX_RECENT];          // newest first
} Settings;

extern Settings g_settings;
extern Arena g_settings_arena;        // the text fields of every Settings loaded; UI thread only
extern bool g_settings_test;          // --auto: the test key is used

Err settings_init(void);              // the arena, before anything else here
// The defaults wx has when a value is missing.
void settings_defaults(Settings *s);
// Missing values keep what s holds. No key at all is not an error. test: the test key, not the real one.
Err settings_load(Settings *s, bool test);
Err settings_save(const Settings *s, bool test);
// The key's last write time, to show a run did not touch it.
Err settings_key_time(bool test, FILETIME *out);
// Deletes the test key and everything below it; true when it is gone.
bool settings_delete_test(void);
// s with the command line's overrides (g_cmdline.over) in place: what this run uses.
void settings_effective(const Settings *s, Settings *out);
// Hands the symbol and capture settings in effect to the core: sleepy_init the first time.
Err settings_apply(const Settings *s);

// Moves the file to the front of the list, at most MAX_RECENT; a path compares case-insensitively.
void recent_add(Settings *s, Str path);
void recent_remove(Settings *s, int index);
