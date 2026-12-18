// The command line, read as wx's wxCmdLineParser read it for the wx GUI: an option starts with
// '/', '-' or "--"; a value follows ':', '=' or a space, and a number may follow its name directly.
#include "cmdline.h"

Cmdline g_cmdline;

enum { K_SWITCH, K_TEXT, K_NUMBER, K_NEGATABLE };   // K_NEGATABLE: a trailing '-' turns it off
enum { O_H, O_QMARK, O_R, O_A, O_I, O_O, O_D, O_T, O_Q, O_WINE, O_MINGW, O_MT, O_MBT, O_THREAD, O_MINIDUMP,
       O_SAMPLERATE, O_CPUONLY, O_FLAMEGRAPH, O_SYMSEARCHPATH, O_SYMCACHEDIR, O_USESYMSERVER, O_SYMSERVER, O_LIGHT,
       O_DARK, O_AUTO, O_VIEWS_ONLY, O_PROFILE_ONLY, O_SOURCE_ONLY, O_V, O_TEST_SETTINGS, O_COUNT };

#define T(x) STR_INIT(L"" x)
// wx's texts. No help: not listed by /h.
static const struct { Str name; int kind; Str value; Str help; } options[O_COUNT] = {
    [O_H] = { T("h"), K_SWITCH, T(""), T("Displays help on the command line parameters.") },
    [O_QMARK] = { T("?"), K_SWITCH, T(""), T("") },
    [O_R] = { T("r"), K_TEXT, T("<command>"), T("Runs an executable and profiles it.") },
    [O_A] = { T("a"), K_TEXT, T("<pid>"), T("Attaches to a process (by its PID) and profiles it.") },
    [O_I] = { T("i"), K_TEXT, T("<file>"), T("Loads an existing profile from a file.") },
    [O_O] = { T("o"), K_TEXT, T("<file>"), T("Saves the captured profile to the given file.") },
    [O_D] = { T("d"), K_NUMBER, T("<n>"), T("Waits N seconds before beginning capture.") },
    [O_T] = { T("t"), K_NUMBER, T("<n>"), T("Stops capturing automatically after N seconds time.") },
    [O_Q] = { T("q"), K_SWITCH, T(""), T("Quiet mode (no error messages will be shown).") },
    [O_WINE] = { T("wine"), K_SWITCH, T(""), T("Use Wine DbgHelp.") },
    [O_MINGW] = { T("mingw"), K_SWITCH, T(""), T("Use Dr. MinGW DbgHelp.") },
    [O_MT] = { T("mt"), K_SWITCH, T(""), T("When attaching a process, profiles only main thread.") },
    [O_MBT] = { T("mbt"), K_SWITCH, T(""), T("When attaching a process, profiles only most busy thread.") },
    [O_THREAD] = { T("thread"), K_TEXT, T("<tid,...>"),
                   T("Profiles the specified thread(s) in the process, multiple threads must be in a "
                     "comma-delimited list without spaces (See /a for specifying the process ID). Examples: "
                     "`/thread:2124` or `/thread:8086,24601,42`") },
    [O_MINIDUMP] = { T("minidump"), K_NUMBER, T("<n>"), T("capture a minidump after N seconds time.") },
    [O_SAMPLERATE] = { T("samplerate"), K_NUMBER, T("<n>"), T("set the sample rate speed") },
    [O_CPUONLY] = { T("cpuonly"), K_SWITCH, T(""),
                    T("Counts only CPU time: weights each sample by how long the thread ran.") },
    [O_FLAMEGRAPH] = { T("flamegraph"), K_SWITCH, T(""),
                       T("With /o, writes folded stacks for flamegraph.pl instead of a profile file.") },
    [O_SYMSEARCHPATH] = { T("symsearchpath"), K_TEXT, T("<path>"), T("Specify the symbol search path.") },
    [O_SYMCACHEDIR] = { T("symcachedir"), K_TEXT, T("<dir>"), T("Specify the directory to use for the symbol cache.") },
    [O_USESYMSERVER] = { T("usesymserver"), K_NEGATABLE, T(""), T("Use a symbol server.") },
    [O_SYMSERVER] = { T("symserver"), K_TEXT, T("<url>"), T("Specify the symbol server path/URL.") },
    [O_LIGHT] = { T("light"), K_SWITCH, T(""), T("Light appearance for this run.") },
    [O_DARK] = { T("dark"), K_SWITCH, T(""), T("Dark appearance for this run.") },
    [O_AUTO] = { T("auto"), K_SWITCH, T(""), T("") },                    // the self-test
    [O_VIEWS_ONLY] = { T("views-only"), K_SWITCH, T(""), T("") },        // with --auto: the open and view tests
    [O_PROFILE_ONLY] = { T("profile-only"), K_SWITCH, T(""), T("") },    // with --auto: the capture flow tests
    [O_SOURCE_ONLY] = { T("source-only"), K_SWITCH, T(""), T("") },      // with --auto: open and Source view
    [O_V] = { T("v"), K_SWITCH, T(""), T("") },                          // diagnostics on the console
    [O_TEST_SETTINGS] = { T("test-settings"), K_SWITCH, T(""), T("") },  // the test key, removed at exit
};
#undef T

Err cmdline_parse(int argc, wchar_t **argv, Arena *arena, Cmdline *out, Buf *error)
{
    *out = (Cmdline){ .time_limit_s = -1, .attach_mode = SLEEPY_ATTACH_ALL_THREADS, .mode = -1,
                      .run = STR_INIT(L""), .load = STR_INIT(L""), .save = STR_INIT(L"") };
    bool given[O_COUNT] = { 0 }, negated = false;
    Str values[O_COUNT] = { 0 }, file = { 0, L"" };
    for (int i = 1; i < argc; i++) {
        Str arg = str_from_win32(argv[i], 32768);
        if (!arg.len)
            continue;
        if (arg.chars[0] != L'/' && arg.chars[0] != L'-') {
            if (file.len) {
                buf_printf(error, "Unexpected parameter '%.*ls'.", STR_ARG(arg));
                return ERR_FORMAT;
            }
            file = arg;
            continue;
        }
        // The longest name that the rest starts with and that what follows it suits.
        Str rest = str_sub(arg, str_starts(arg, STR(L"--")) ? 2 : 1, -1);
        int best = -1;
        for (int o = 0; o < O_COUNT; o++) {
            Str name = options[o].name;
            int kind = options[o].kind;
            if (!str_starts(rest, name) || (best >= 0 && options[best].name.len >= name.len))
                continue;
            wchar_t c = rest.len > name.len ? rest.chars[name.len] : 0;
            if (c == 0 || ((kind == K_TEXT || kind == K_NUMBER) && (c == L':' || c == L'=')) ||
                (kind == K_NUMBER && (c == L'-' || (c >= L'0' && c <= L'9'))) ||
                (kind == K_NEGATABLE && c == L'-' && rest.len == name.len + 1))
                best = o;
        }
        if (best < 0) {
            buf_printf(error, "Unknown option '%.*ls'.", STR_ARG(arg));
            return ERR_FORMAT;
        }
        given[best] = true;
        Str after = str_sub(rest, options[best].name.len, -1);
        if (options[best].kind == K_NEGATABLE) {
            negated = after.len > 0;
        } else if (options[best].kind != K_SWITCH) {
            if (after.len && (after.chars[0] == L':' || after.chars[0] == L'='))
                after = str_sub(after, 1, -1);
            else if (!after.len && i + 1 < argc)
                after = str_from_win32(argv[++i], 32768);
            if (!after.len) {
                buf_printf(error, "Option '/%.*ls' requires a value.", STR_ARG(options[best].name));
                return ERR_FORMAT;
            }
            values[best] = after;
        }
    }
    if (given[O_H] || given[O_QMARK]) {
        out->help = true;
        return OK;
    }
    out->quiet = given[O_Q];

    int numbers[O_COUNT] = { 0 };
    for (int o = 0; o < O_COUNT; o++)
        if (given[o] && options[o].kind == K_NUMBER && str_to_int(values[o], &numbers[o]) != OK) {
            buf_printf(error, "'%.*ls' is not a correct numeric value for option '/%.*ls'.", STR_ARG(values[o]),
                       STR_ARG(options[o].name));
            return ERR_FORMAT;
        }
    if (given[O_R] && (given[O_I] || file.len)) {
        buf_put(error, STR(L"/r and /i cannot be used together."));
        return ERR_FORMAT;
    }
    if (given[O_R] && given[O_A]) {
        buf_put(error, STR(L"/r and /a cannot be used together."));
        return ERR_FORMAT;
    }
    if (given[O_THREAD] && !given[O_A]) {
        buf_put(error, STR(L"/thread needs /a to say which process the threads belong to."));
        return ERR_FORMAT;
    }
    if (given[O_FLAMEGRAPH] && !given[O_O]) {
        buf_put(error, STR(L"/flamegraph needs /o to say where to write the folded stacks."));
        return ERR_FORMAT;
    }
    if (given[O_D] && (numbers[O_D] < 0 || numbers[O_D] > 0x7fffffff / 1000)) {
        buf_printf(error, "Delay must be between 0 and %d seconds.", 0x7fffffff / 1000);
        return ERR_FORMAT;
    }
    out->delay_s = numbers[O_D];
    if (given[O_T] && numbers[O_T] < 1) {
        buf_put(error, STR(L"Capture time must be at least 1 second."));
        return ERR_FORMAT;
    }
    if (given[O_T])
        out->time_limit_s = numbers[O_T];
    unsigned long long pid = 0;
    if (given[O_A] && (str_to_u64(values[O_A], 10, &pid) != OK || pid == 0 || pid > 0xffffffffull)) {
        buf_printf(error, "Not valid process id: %.*ls", STR_ARG(values[O_A]));
        return ERR_FORMAT;
    }
    out->pid = (unsigned)pid;

    if (given[O_THREAD]) {
        Str list = values[O_THREAD];
        unsigned *tids = ARENA_NEW(arena, unsigned, list.len / 2 + 1);   // at most one per two characters
        if (!tids)
            return ERR_FULL;
        int n = 0;
        for (Str rest = list;;) {
            int at = str_find_char(rest, L',');
            Str one = str_sub(rest, 0, at < 0 ? rest.len : at);
            unsigned long long tid;
            if (str_to_u64(one, 10, &tid) != OK || tid == 0 || tid > 0xffffffffull) {
                // Profiling other threads than were asked for would mislead.
                buf_printf(error, "Malformed thread ID in /thread option: \"%.*ls\"", STR_ARG(one));
                return ERR_FORMAT;
            }
            bool seen = false;
            for (int k = 0; k < n; k++)
                seen |= tids[k] == (unsigned)tid;
            if (!seen)
                tids[n++] = (unsigned)tid;
            if (at < 0)
                break;
            rest = str_sub(rest, at + 1, -1);
        }
        out->threads = tids;
        out->nthreads = n;
    }

    // Texts: copies, the files as full paths.
    if (given[O_R] && str_copy(arena, values[O_R], &out->run) != OK)
        return ERR_FULL;
    const struct { Str from; Str *to; } files[] = { { file.len ? file : values[O_I], &out->load },
                                                    { values[O_O], &out->save } };
    for (int f = 0; f < COUNTOF(files); f++) {
        if (!files[f].from.len)
            continue;
        Path given_path;
        Buf full;
        if (path_set(&given_path, files[f].from) != OK || buf_in_arena(arena, PATH_CAP, &full) != OK)
            return ERR_FULL;
        DWORD n = GetFullPathNameW(path_cstr(&given_path), PATH_CAP, buf_room(&full), NULL);
        if (n == 0 || n >= PATH_CAP) {
            buf_printf(error, "Not a usable file name: %.*ls", STR_ARG(files[f].from));
            return ERR_FORMAT;
        }
        buf_wrote(&full, (int)n);
        *files[f].to = buf_str(&full);
    }

    Overrides *ov = &out->over;
    if (given[O_SYMSEARCHPATH]) {
        ov->given |= OV_SEARCH_PATH;
        if (str_copy(arena, values[O_SYMSEARCHPATH], &ov->search_path) != OK)
            return ERR_FULL;
    }
    if (given[O_SYMCACHEDIR]) {
        ov->given |= OV_CACHE;
        if (str_copy(arena, values[O_SYMCACHEDIR], &ov->cache) != OK)
            return ERR_FULL;
    }
    if (given[O_SYMSERVER]) {
        ov->given |= OV_SERVER;
        if (str_copy(arena, values[O_SYMSERVER], &ov->server) != OK)
            return ERR_FULL;
    }
    if (given[O_USESYMSERVER]) {
        ov->given |= OV_USE_SERVER;
        ov->use_server = !negated;
    }
    if (given[O_WINE] || given[O_MINGW]) {
        ov->given |= OV_USE_WINE;
        ov->use_wine = !given[O_MINGW];   // as wx: /mingw wins
    }
    if (given[O_MINIDUMP]) {
        ov->given |= OV_MINIDUMP;
        ov->save_minidump = numbers[O_MINIDUMP];
    }
    if (given[O_SAMPLERATE]) {
        ov->given |= OV_THROTTLE;
        ov->throttle = numbers[O_SAMPLERATE] < 1 ? 1 : numbers[O_SAMPLERATE] > 100 ? 100 : numbers[O_SAMPLERATE];
    }
    out->cpu_only = given[O_CPUONLY];
    out->flamegraph = given[O_FLAMEGRAPH];
    out->attach_mode = given[O_MBT] ? SLEEPY_ATTACH_BUSIEST_THREAD
                     : given[O_MT] ? SLEEPY_ATTACH_MAIN_THREAD : SLEEPY_ATTACH_ALL_THREADS;
    out->mode = given[O_DARK] ? 1 : given[O_LIGHT] ? 0 : -1;
    out->autorun = given[O_AUTO];
    out->views_only = given[O_VIEWS_ONLY];
    out->profile_only = given[O_PROFILE_ONLY];
    out->source_only = given[O_SOURCE_ONLY];
    out->verbose = given[O_V];
    out->test_settings = given[O_TEST_SETTINGS];
    return OK;
}

void cmdline_usage(Buf *out)
{
    buf_put(out, STR(L"Usage: [options] [file.sleepy]\r\n"
                     L"Options start with / or -; a value follows ':', '=' or a space.\r\n"));
    for (int o = 0; o < O_COUNT; o++) {
        if (!options[o].help.len)
            continue;
        int start = out->len;
        buf_printf(out, "  /%.*ls", STR_ARG(options[o].name));
        if (options[o].kind == K_NEGATABLE)
            buf_put(out, STR(L"[-]"));
        else if (options[o].value.len)
            buf_printf(out, ":%.*ls", STR_ARG(options[o].value));
        while (out->len - start < 24 && !out->over)
            buf_putc(out, L' ');
        buf_printf(out, " %.*ls\r\n", STR_ARG(options[o].help));
    }
}
