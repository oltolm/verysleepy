// Settings in the registry, written like wxConfig does: DWORD for numbers and flags (a negative
// number as its two's complement), REG_SZ for text, file1..file9 for the recent files.
#include "settings.h"
#include "cmdline.h"
#include "appinfo.h"

Settings g_settings;
Arena g_settings_arena;
bool g_settings_test;

static const wchar_t real_key[] = L"Software\\" VENDOR "\\" APPNAME;
static const wchar_t test_key[] = L"Software\\" VENDOR "\\" APPNAME " (test)";

enum { F_TEXT, F_INT };
static const struct { const wchar_t *name; size_t offset; int kind; } fields[] = {
    { L"SymbolSearchPath", offsetof(Settings, search_path), F_TEXT },
    { L"UseSymbolServer", offsetof(Settings, use_server), F_INT },
    { L"SymbolServer", offsetof(Settings, server), F_TEXT },
    { L"SymbolCache", offsetof(Settings, cache), F_TEXT },
    { L"UseWine", offsetof(Settings, use_wine), F_INT },
    { L"Appearance", offsetof(Settings, appearance), F_INT },
    { L"SaveMinidump", offsetof(Settings, save_minidump), F_INT },
    { L"SpeedThrottle", offsetof(Settings, throttle), F_INT },
    { L"MainWinCollapseOS", offsetof(Settings, collapse_os), F_INT },
    { L"MainWinMaximized", offsetof(Settings, maximized), F_INT },
    { L"MainWinX", offsetof(Settings, x), F_INT },
    { L"MainWinY", offsetof(Settings, y), F_INT },
    { L"MainWinW", offsetof(Settings, w), F_INT },
    { L"MainWinH", offsetof(Settings, h), F_INT },
    { L"NgLayout", offsetof(Settings, layout), F_TEXT },
    { L"NgLayoutAverages", offsetof(Settings, layout_averages), F_TEXT },
    { L"PrevProcess", offsetof(Settings, prev_process), F_TEXT },
    { L"PrevLaunchPath", offsetof(Settings, prev_launch_path), F_TEXT },
    { L"PrevLaunchCwd", offsetof(Settings, prev_launch_cwd), F_TEXT },
};

// Named after wx's lists (its widths were pixels at some DPI, kept per column title; ours are DIPs).
static const wchar_t *const column_names[NCOLS] = {
    L"NgColumnsFunctionsList", L"NgColumnsCallersList", L"NgColumnsCalleesList", L"NgColumnsCallStackList",
    L"NgColumnsFilterThreadsList", L"NgColumnsThreadSamplesList", L"NgColumnsProcessPickerList",
    L"NgColumnsThreadPickerList",
};

static const wchar_t *const recent_names[MAX_RECENT] = {
    L"file1", L"file2", L"file3", L"file4", L"file5", L"file6", L"file7", L"file8", L"file9",
};

Err settings_init(void)
{
    return arena_init(&g_settings_arena, 4 << 20);
}

void settings_defaults(Settings *s)
{
    *s = (Settings){ .use_server = 1, .appearance = APPEAR_SYSTEM, .save_minidump = -1, .throttle = 100,
                     .collapse_os = 1, .server = STR_INIT(L"https://msdl.microsoft.com/download/symbols"),
                     .search_path = STR_INIT(L""), .cache = STR_INIT(L""), .layout = STR_INIT(L""), .layout_averages = STR_INIT(L""),
                     .prev_process = STR_INIT(L""), .prev_launch_path = STR_INIT(L""), .prev_launch_cwd = STR_INIT(L"") };
    PWSTR local DEFER(defer_co_free) = NULL;
    Buf cache;
    if (SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &local) == S_OK &&
        buf_in_arena(&g_settings_arena, PATH_CAP, &cache) == OK) {
        buf_put(&cache, str_from_win32(local, PATH_CAP));
        buf_put(&cache, STR(L"\\sleepy"));
        if (!cache.over)
            s->cache = buf_str(&cache);
    }
    s->columns = ARENA_NEW(&g_settings_arena, Buf, NCOLS);
    for (int i = 0; s->columns && i < NCOLS; i++)
        if (buf_in_arena(&g_settings_arena, COLS_CAP, &s->columns[i]) != OK)
            s->columns = NULL;
}

// A REG_SZ value into the arena; false when it is missing or does not fit.
static bool read_text(HKEY key, const wchar_t *name, Str *out)
{
    DWORD size = 0;
    if (RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, NULL, &size) != ERROR_SUCCESS)
        return false;
    int chars = (int)(size / sizeof(wchar_t)) + 1;
    wchar_t *p = ARENA_NEW(&g_settings_arena, wchar_t, chars);
    size = (DWORD)chars * sizeof(wchar_t);
    if (!p || RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, p, &size) != ERROR_SUCCESS)
        return false;
    *out = str_from_win32(p, chars);
    return true;
}

Err settings_load(Settings *s, bool test)
{
    HKEY key DEFER(defer_close_key) = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, test ? test_key : real_key, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return OK;
    for (int i = 0; i < COUNTOF(fields); i++) {
        char *at = (char *)s + fields[i].offset;
        if (fields[i].kind == F_TEXT) {
            Str text;
            if (read_text(key, fields[i].name, &text))
                *(Str *)at = text;
        } else {
            DWORD value, size = sizeof value;
            if (RegGetValueW(key, NULL, fields[i].name, RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS)
                *(int *)at = (int)value;
        }
    }
    if (s->appearance < APPEAR_LIGHT || s->appearance > APPEAR_SYSTEM)
        s->appearance = APPEAR_SYSTEM;
    for (int i = 0; s->columns && i < NCOLS; i++) {
        ARENA_SCOPE(scope, &g_settings_arena);
        Str text;
        if (read_text(key, column_names[i], &text)) {
            buf_clear(&s->columns[i]);
            buf_put(&s->columns[i], text);
            if (s->columns[i].over)
                buf_clear(&s->columns[i]);   // not ours
        }
    }
    s->nrecent = 0;
    for (int i = 0; i < MAX_RECENT; i++) {
        ARENA_SCOPE(scope, &g_settings_arena);
        Str text;
        if (read_text(key, recent_names[i], &text) && text.len && path_set(&s->recent[s->nrecent], text) == OK)
            s->nrecent++;
    }
    return OK;
}

static LSTATUS write_text(HKEY key, const wchar_t *name, Str text)
{
    ARENA_SCOPE(scope, &g_settings_arena);
    Buf b;
    if (buf_in_arena(&g_settings_arena, text.len + 1, &b) != OK)
        return ERROR_NOT_ENOUGH_MEMORY;
    buf_put(&b, text);
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)buf_cstr(&b), (DWORD)(b.len + 1) * sizeof(wchar_t));
}

Err settings_save(const Settings *s, bool test)
{
    HKEY key DEFER(defer_close_key) = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, test ? test_key : real_key, 0, NULL, 0, KEY_WRITE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return ERR_WIN32;
    Err e = OK;
    for (int i = 0; i < COUNTOF(fields); i++) {
        const char *at = (const char *)s + fields[i].offset;
        LSTATUS r;
        if (fields[i].kind == F_TEXT) {
            Str text = *(const Str *)at;
            if ((fields[i].offset == offsetof(Settings, layout) || fields[i].offset == offsetof(Settings, layout_averages)) &&
                !text.len)
                continue;   // none saved
            r = write_text(key, fields[i].name, text);
        } else {
            DWORD value = (DWORD)*(const int *)at;
            r = RegSetValueExW(key, fields[i].name, 0, REG_DWORD, (const BYTE *)&value, sizeof value);
        }
        if (r != ERROR_SUCCESS)
            e = ERR_WIN32;
    }
    for (int i = 0; s->columns && i < NCOLS; i++)
        if (s->columns[i].len && write_text(key, column_names[i], buf_str(&s->columns[i])) != ERROR_SUCCESS)
            e = ERR_WIN32;
    for (int i = 0; i < MAX_RECENT; i++)   // wx writes the unused slots as empty strings
        if (write_text(key, recent_names[i], i < s->nrecent ? path_str(&s->recent[i]) : STR(L"")) != ERROR_SUCCESS)
            e = ERR_WIN32;
    return e;
}

Err settings_key_time(bool test, FILETIME *out)
{
    HKEY key DEFER(defer_close_key) = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, test ? test_key : real_key, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return ERR_WIN32;
    return RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, out) == ERROR_SUCCESS
         ? OK : ERR_WIN32;
}

bool settings_delete_test(void)
{
    if (RegDeleteTreeW(HKEY_CURRENT_USER, test_key) == ERROR_SUCCESS)
        RegDeleteKeyW(HKEY_CURRENT_USER, test_key);   // the tree call may leave the key itself
    HKEY key DEFER(defer_close_key) = NULL;
    return RegOpenKeyExW(HKEY_CURRENT_USER, test_key, 0, KEY_READ, &key) != ERROR_SUCCESS;
}

void settings_effective(const Settings *s, Settings *out)
{
    const Overrides *o = &g_cmdline.over;
    *out = *s;
    if (o->given & OV_SEARCH_PATH)
        out->search_path = o->search_path;
    if (o->given & OV_SERVER)
        out->server = o->server;
    if (o->given & OV_CACHE)
        out->cache = o->cache;
    if (o->given & OV_USE_SERVER)
        out->use_server = o->use_server;
    if (o->given & OV_USE_WINE)
        out->use_wine = o->use_wine;
    if (o->given & OV_MINIDUMP)
        out->save_minidump = o->save_minidump;
    if (o->given & OV_THROTTLE)
        out->throttle = o->throttle;
}

Err settings_apply(const Settings *saved)
{
    static bool initialized;
    Settings s;
    settings_effective(saved, &s);
    SleepySettings ss = {
        .symbol_search_path = s.search_path,
        .symbol_server = s.server,
        .symbol_cache_dir = s.cache,
        .use_symbol_server = s.use_server != 0,
        .use_wine = s.use_wine != 0,
        .cpu_only = g_cmdline.cpu_only,
        .save_minidump_s = s.save_minidump,
        .throttle = s.throttle,
        .attach_mode = (SleepyAttachMode)g_cmdline.attach_mode,
    };
    if ((initialized ? sleepy_set_settings(&ss) : sleepy_init(&ss)) != SLEEPY_OK)
        return ERR_CORE;
    initialized = true;
    return OK;
}

// The list is short and ordered newest first, so an array with moves is the right shape.
void recent_add(Settings *s, Str path)
{
    Path p;
    if (path.len <= 0 || path_set(&p, path) != OK)
        return;
    int at = 0;
    while (at < s->nrecent && !str_eq_nocase(path_str(&s->recent[at]), path))
        at++;
    if (at == s->nrecent) {
        if (s->nrecent < MAX_RECENT)
            s->nrecent++;
        at = s->nrecent - 1;
    }
    mem_move(&s->recent[1], &s->recent[0], (size_t)at * sizeof s->recent[0]);
    s->recent[0] = p;
}

void recent_remove(Settings *s, int index)
{
    if (index < 0 || index >= s->nrecent)
        return;
    mem_move(&s->recent[index], &s->recent[index + 1], (size_t)(s->nrecent - index - 1) * sizeof s->recent[0]);
    s->nrecent--;
}
