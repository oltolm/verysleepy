// The command line: the wx GUI's options (/r, /a, /i, /o, /t, ...; '/' or '-', a value after
// ':', '=' or a space) and the new GUI's own switches (--auto, --light, ...).
#pragma once
#include "base.h"

enum { OV_SEARCH_PATH = 1, OV_SERVER = 2, OV_CACHE = 4, OV_USE_SERVER = 8, OV_USE_WINE = 16, OV_MINIDUMP = 32,
       OV_THROTTLE = 64 };

// Settings given for this run only: they win over the saved ones and are not saved. Options shows
// them disabled, as wx's does.
typedef struct {
    unsigned given;                   // OV_* bits
    Str search_path, server, cache;
    int use_server, use_wine, save_minidump, throttle;
} Overrides;

typedef struct {
    Str run;                          // /r: the command to launch and profile
    unsigned pid;                     // /a: the process to attach to, 0 for none
    Str load, save;                   // /i or the file argument; /o (full paths)
    int delay_s;                      // /d, 0 for none
    int time_limit_s;                 // /t, -1 for none
    int nthreads;
    unsigned *threads COUNTED_BY(nthreads);   // /thread, with /a
    bool quiet, help;
    bool cpu_only;                    // /cpuonly
    bool flamegraph;                  // /flamegraph: /o writes folded stacks for flamegraph.pl
    int attach_mode;                  // SleepyAttachMode: /mt, /mbt
    Overrides over;
    // The new GUI's own.
    bool autorun, views_only, profile_only, source_only, verbose, test_settings;
    int mode;                         // --light 0, --dark 1, -1 for neither
} Cmdline;

extern Cmdline g_cmdline;

// Texts go to arena. ERR_FORMAT: error says what is wrong, for the user.
[[nodiscard]] Err cmdline_parse(int argc, wchar_t **argv, Arena *arena, Cmdline *out, Buf *error);
// The options and what they do, as /h shows them.
void cmdline_usage(Buf *out);
