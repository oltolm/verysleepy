// Source view on Scintilla + Lexilla, linked statically. Everything goes through SCI_* messages by the
// direct function, on the UI thread only; the file is read on a pool thread and handed over by a message.
#include "source.h"
#include "logview.h"
#include "statusbar.h"
#include "open.h"
#include "Scintilla.h"
#include "SciLexer.h"
#include "Lexilla.h"

volatile int g_source_applied;

static HWND view;
static SciFnDirect direct;
static sptr_t direct_ptr;
#define SCI(msg, w, l) direct(direct_ptr, (msg), (uptr_t)(w), (sptr_t)(l))

enum { STYLE_SAMPLES = STYLE_LASTPREDEFINED + 1 };   // the sample counts in the text margin
enum { MARK_FOCUS, MARK_HOT1, MARK_HOT2 };           // background markers, drawn in this order
enum { MODE_NONE, MODE_PLAIN, MODE_CPP };
enum { MAX_FILE = 128 << 20 };

typedef struct {
    COLORREF bg, fg, comment, number, keyword, control, string, preproc, op, ident, type, escape,
             linenum, sel, sel_off, caret, caretline, cost, focus, hot1, hot2;
} Palette;

// VS Code Dark Modern (dark_modern.json, over dark_plus.json and dark_vs.json). Keys, in field order:
// editor.background, editor.foreground; token scopes comment, constant.numeric, storage.type / keyword,
// keyword.control, string, meta.preprocessor, keyword.operator, variable, entity.name.type,
// constant.character.escape; editorLineNumber.foreground, editor.selectionBackground (built-in default),
// editor.inactiveSelectionBackground, editorCursor.foreground (default), editor.lineHighlightBorder (default),
// chat.editedFileForeground (the sample counts), peekViewResult.matchHighlightBackground (the focused
// function's line, flattened onto the editor background), editor.findMatchBackground,
// editorWarning.foreground and editorError.foreground (the hot lines, drawn faintly).
static const Palette dark_modern = {
    RGB(0x1F, 0x1F, 0x1F), RGB(0xCC, 0xCC, 0xCC), RGB(0x6A, 0x99, 0x55), RGB(0xB5, 0xCE, 0xA8),
    RGB(0x56, 0x9C, 0xD6), RGB(0xC5, 0x86, 0xC0), RGB(0xCE, 0x91, 0x78), RGB(0x56, 0x9C, 0xD6),
    RGB(0xD4, 0xD4, 0xD4), RGB(0x9C, 0xDC, 0xFE), RGB(0x4E, 0xC9, 0xB0), RGB(0xD7, 0xBA, 0x7D),
    RGB(0x6E, 0x76, 0x81), RGB(0x26, 0x4F, 0x78), RGB(0x3A, 0x3D, 0x41), RGB(0xAE, 0xAF, 0xAD),
    RGB(0x28, 0x28, 0x28), RGB(0xE2, 0xC0, 0x8D), RGB(0x5D, 0x46, 0x16), RGB(0xCC, 0xA7, 0x00),
    RGB(0xF1, 0x4C, 0x4C),
};

// VS Code Light Modern (light_modern.json, over light_plus.json and light_vs.json), same keys; the hot
// levels are editorWarning.foreground and editorError.foreground (defaults; Light Modern sets neither).
static const Palette light_modern = {
    RGB(0xFF, 0xFF, 0xFF), RGB(0x3B, 0x3B, 0x3B), RGB(0x00, 0x80, 0x00), RGB(0x09, 0x86, 0x58),
    RGB(0x00, 0x00, 0xFF), RGB(0xAF, 0x00, 0xDB), RGB(0xA3, 0x15, 0x15), RGB(0x00, 0x00, 0xFF),
    RGB(0x00, 0x00, 0x00), RGB(0x00, 0x10, 0x80), RGB(0x26, 0x7F, 0x99), RGB(0xEE, 0x00, 0x00),
    RGB(0x6E, 0x76, 0x81), RGB(0xAD, 0xD6, 0xFF), RGB(0xE5, 0xEB, 0xF1), RGB(0x00, 0x00, 0x00),
    RGB(0xEE, 0xEE, 0xEE), RGB(0x89, 0x55, 0x03), RGB(0xE4, 0xCC, 0x9D), RGB(0xBF, 0x88, 0x03),
    RGB(0xE5, 0x14, 0x00),
};

// What is shown now. mode says whether a file (cpp lexer, margins) or a message (plain) is in the view.
static int mode;
static int request;               // the newest request; older answers are dropped
static bool have_loaded;          // the text is the file 'loaded'
static Path loaded;
static FILETIME loaded_time;
static ULONGLONG loaded_size;
static int shown_line;            // the line the file was last centred on
static int pending_centre;        // a 1-based line to centre once the window has a size
static BYTES(widest, 32);         // the widest count text; sizes the margin
static Arena scratch;             // UI thread: message texts, reset after each use

// A request to the pool thread and its answer. Each job owns an arena (reserved when it starts,
// released when the UI has consumed the answer): the UI fills it before queueing, the worker
// until it posts the answer, the UI again after that.
typedef struct {
    Arena arena;
    volatile LONG busy;
    int request;
    Path path;
    int line;
    bool known;                   // the view holds this file as of known_time / known_size
    FILETIME known_time;
    ULONGLONG known_size;
    int ncounts;
    double *counts REGION_IN(arena) COUNTED_BY(ncounts);   // line n at counts[n], copied from the core
    bool failed, unchanged;
    FILETIME time;
    ULONGLONG size;
    Bytes text;                   // UTF-8, in the arena
} Job;

enum { MAX_JOBS = 8 };            // older answers are dropped, so only a burst of requests fills these
static Job jobs[MAX_JOBS];

static void job_free(Job *j)
{
    arena_release(&j->arena);
    InterlockedExchange(&j->busy, 0);
}

Err source_create(HWND parent, int id, HWND *out)
{
    static bool registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered && !Scintilla_RegisterClasses(inst))
        return ERR_WIN32;
    registered = true;
    HWND h = CreateWindowExW(0, L"Scintilla", L"", WS_CHILD | WS_VSCROLL | WS_HSCROLL | WS_CLIPCHILDREN,
                             0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, inst, NULL);
    if (!h)
        return ERR_WIN32;
    direct = (SciFnDirect)SendMessageW(h, SCI_GETDIRECTFUNCTION, 0, 0);
    direct_ptr = SendMessageW(h, SCI_GETDIRECTPOINTER, 0, 0);
    view = h;
    if (!direct || !direct_ptr)
        return ERR_WIN32;
    SCI(SCI_SETCODEPAGE, SC_CP_UTF8, 0);
    SCI(SCI_SETTABWIDTH, 8, 0);
    SCI(SCI_SETMODEVENTMASK, 0, 0);   // no SCN_MODIFIED: clearing the margin texts sends one per line
    SCI(SCI_SETSCROLLWIDTH, 1, 0);
    SCI(SCI_SETSCROLLWIDTHTRACKING, 1, 0);
    SCI(SCI_SETMARGINS, 2, 0);
    SCI(SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
    SCI(SCI_SETMARGINTYPEN, 1, SC_MARGIN_RTEXT);
    SCI(SCI_SETMARGINMASKN, 1, 7);   // background markers are only drawn if some margin's mask has them
    SCI(SCI_SETCARETLINEVISIBLE, 1, 0);
    for (int m = MARK_FOCUS; m <= MARK_HOT2; m++)
        SCI(SCI_MARKERDEFINE, m, SC_MARK_BACKGROUND);
    if (arena_init(&scratch, 1 << 20) != OK)
        return ERR_WIN32;
    bytes_put_str(&widest, STR(L"9.99s "));   // fits: the buffer is 32 bytes
    *out = h;
    source_reset();
    return OK;
}

// Margin widths from the lines and the widest count text; none while a message is shown.
static void widths(void)
{
    if (mode != MODE_CPP) {
        SCI(SCI_SETMARGINWIDTHN, 0, 0);
        SCI(SCI_SETMARGINWIDTHN, 1, 0);
        return;
    }
    BYTES(nines, 16);
    int digits = 0;
    for (int n = (int)SCI(SCI_GETLINECOUNT, 0, 0); n; n /= 10)
        digits++;
    for (int i = 0; i < (digits > 4 ? digits : 4); i++)
        bytes_put(&nines, "9", 1);   // 15 digits at most
    SCI(SCI_SETMARGINWIDTHN, 0, SCI(SCI_TEXTWIDTH, STYLE_LINENUMBER, bytes_cstr(&nines)) + S(8));
    SCI(SCI_SETMARGINWIDTHN, 1, SCI(SCI_TEXTWIDTH, STYLE_SAMPLES, bytes_cstr(&widest)) + S(4));
}

void source_dpi(void)
{
    widths();
}

void source_theme(int dark)
{
    const Palette *p = dark ? &dark_modern : &light_modern;
    SetWindowTheme(view, dark ? L"DarkMode_Explorer" : NULL, NULL);
    LONG_PTR ex = GetWindowLongPtrW(view, GWL_EXSTYLE);
    SetWindowLongPtrW(view, GWL_EXSTYLE, dark ? ex & ~WS_EX_CLIENTEDGE : ex | WS_EX_CLIENTEDGE);
    SetWindowPos(view, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    SCI(SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas");
    SCI(SCI_STYLESETSIZE, STYLE_DEFAULT, 10);
    SCI(SCI_STYLESETFORE, STYLE_DEFAULT, p->fg);
    SCI(SCI_STYLESETBACK, STYLE_DEFAULT, p->bg);
    SCI(SCI_STYLECLEARALL, 0, 0);
    const COLORREF styles[][2] = {
        { SCE_C_COMMENT, p->comment }, { SCE_C_COMMENTLINE, p->comment }, { SCE_C_COMMENTDOC, p->comment },
        { SCE_C_COMMENTLINEDOC, p->comment }, { SCE_C_COMMENTDOCKEYWORD, p->comment },
        { SCE_C_COMMENTDOCKEYWORDERROR, p->comment }, { SCE_C_PREPROCESSORCOMMENT, p->comment },
        { SCE_C_PREPROCESSORCOMMENTDOC, p->comment }, { SCE_C_NUMBER, p->number }, { SCE_C_WORD, p->keyword },
        { SCE_C_WORD2, p->control }, { SCE_C_STRING, p->string }, { SCE_C_CHARACTER, p->string },
        { SCE_C_STRINGEOL, p->string }, { SCE_C_VERBATIM, p->string }, { SCE_C_STRINGRAW, p->string },
        { SCE_C_PREPROCESSOR, p->preproc }, { SCE_C_OPERATOR, p->op }, { SCE_C_IDENTIFIER, p->ident },
        { SCE_C_GLOBALCLASS, p->type }, { SCE_C_ESCAPESEQUENCE, p->escape },
    };
    for (int i = 0; i < COUNTOF(styles); i++)
        SCI(SCI_STYLESETFORE, styles[i][0], styles[i][1]);
    SCI(SCI_STYLESETFORE, STYLE_LINENUMBER, p->linenum);
    SCI(SCI_STYLESETBACK, STYLE_LINENUMBER, p->bg);
    SCI(SCI_STYLESETFORE, STYLE_SAMPLES, p->cost);
    SCI(SCI_STYLESETBACK, STYLE_SAMPLES, p->bg);
    SCI(SCI_SETMARGINBACKN, 0, p->bg);
    SCI(SCI_SETMARGINBACKN, 1, p->bg);
    SCI(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK, p->sel | 0xFF000000);
    SCI(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_INACTIVE_BACK, p->sel_off | 0xFF000000);
    SCI(SCI_SETCARETFORE, p->caret, 0);
    SCI(SCI_SETCARETLINEBACK, p->caretline, 0);
    // In the text area the alpha comes from SCI_MARKERSETALPHA, which also resets the layer.
    SCI(SCI_MARKERSETBACK, MARK_FOCUS, p->focus);
    SCI(SCI_MARKERSETBACK, MARK_HOT1, p->hot1);
    SCI(SCI_MARKERSETBACK, MARK_HOT2, p->hot2);
    SCI(SCI_MARKERSETALPHA, MARK_FOCUS, 0xFF);
    SCI(SCI_MARKERSETALPHA, MARK_HOT1, 0x28);
    SCI(SCI_MARKERSETALPHA, MARK_HOT2, 0x30);
    for (int m = MARK_FOCUS; m <= MARK_HOT2; m++)
        SCI(SCI_MARKERSETLAYER, m, SC_LAYER_UNDER_TEXT);
    widths();
}

// Shows the 1-based line centred and puts the caret on it; waits for a window with a size.
static void centre(int line)
{
    int count = (int)SCI(SCI_GETLINECOUNT, 0, 0);
    int l0 = line < 1 ? 0 : line > count ? count - 1 : line - 1;
    SCI(SCI_GOTOLINE, l0, 0);
    int onscreen = (int)SCI(SCI_LINESONSCREEN, 0, 0);
    if (onscreen <= 1) {
        pending_centre = line;
        return;
    }
    pending_centre = 0;
    int first = l0 - onscreen / 2;
    SCI(SCI_SETFIRSTVISIBLELINE, first < 0 ? 0 : first, 0);
}

void source_layout(void)
{
    if (pending_centre && mode == MODE_CPP)
        centre(pending_centre);
}

// A message in place of a file: no lexer, no margins.
static void plain(Str text)
{
    ARENA_SCOPE(scope, &scratch);
    Bytes utf8;
    if (bytes_in_arena(&scratch, text.len * 3 + 1, &utf8) != OK) {
        log_line(STR(L"out of memory for the source text"));
        return;
    }
    bytes_put_str(&utf8, text);   // 3 bytes per UTF-16 unit at most: it fits
    SCI(SCI_SETREADONLY, 0, 0);
    if (mode != MODE_PLAIN)
        SCI(SCI_SETILEXER, 0, NULL);
    mode = MODE_PLAIN;
    SCI(SCI_MARGINTEXTCLEARALL, 0, 0);
    SCI(SCI_MARKERDELETEALL, -1, 0);
    SCI(SCI_CLEARALL, 0, 0);
    SCI(SCI_ADDTEXT, utf8.len, utf8.chars);
    SCI(SCI_EMPTYUNDOBUFFER, 0, 0);
    SCI(SCI_GOTOPOS, 0, 0);
    widths();
    SCI(SCI_SETREADONLY, 1, 0);
    have_loaded = false;
    pending_centre = 0;
}

void source_reset(void)
{
    request++;
    plain(STR(L"Select a procedure from the list above."));
}

// ---- The worker ------------------------------------------------------------

// Reads the file named by the job and hands it back. A path inside the Visual C runtime sources is
// also tried below the Visual Studio installations the environment names (COMNTOOLS), as wx does.
static void read_file(Job *j)
{
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE f DEFER(defer_close_handle) = CreateFileW(path_cstr(&j->path), GENERIC_READ, share, NULL, OPEN_EXISTING,
                                                     FILE_ATTRIBUTE_NORMAL, NULL);
    static const Str crt_dir = STR_INIT(L"\\crt\\src\\");
    int crt = str_find(path_str(&j->path), crt_dir);
    if (f == INVALID_HANDLE_VALUE && crt >= 0) {
        wchar_t *env = GetEnvironmentStringsW();
        const wchar_t *e = env;
        while (e && *e && f == INVALID_HANDLE_VALUE) {
            int n = 0;
            while (e[n])   // the environment block is Win32's: NUL-separated entries
                n++;
            Str entry = { n, e };
            e += n + 1;
            int eq = str_find_char(entry, L'=');
            Str rest = str_sub(path_str(&j->path), crt + crt_dir.len, -1);
            BUF(other, PATH_CAP);
            if (eq < 0 || str_find(entry, STR(L"COMNTOOLS=")) < 0)
                continue;
            Str tools = str_sub(entry, eq + 1, -1);
            buf_printf(&other, "%.*ls..\\..\\vc\\crt\\src\\%.*ls", STR_ARG(tools), STR_ARG(rest));
            if (buf_err(&other) == OK)
                f = CreateFileW(buf_cstr(&other), GENERIC_READ, share, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        }
        if (env)
            FreeEnvironmentStringsW(env);
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (f == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(f, &info)) {
        j->failed = true;
        return;
    }
    j->time = info.ftLastWriteTime;
    j->size = ((ULONGLONG)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    if (j->known && CompareFileTime(&j->time, &j->known_time) == 0 && j->size == j->known_size) {
        j->unchanged = true;
        return;
    }
    if (j->size > MAX_FILE) {
        j->failed = true;
        return;
    }
    // The raw bytes, with room for a terminator the conversions can look at.
    size_t size = (size_t)j->size;
    unsigned char *raw = ARENA_NEW(&j->arena, unsigned char, size + 4);
    DWORD got = 0;
    if (!raw || (size && !ReadFile(f, raw, (DWORD)size, &got, NULL)) || got != size) {
        j->failed = true;
        return;
    }
    // A byte order mark says UTF-8 or UTF-16; without one the bytes are UTF-8 if they are valid, else ANSI.
    const unsigned char *p = raw;
    int n = (int)size;
    enum { UTF8, UTF16, UTF16_BE, ANSI } enc = UTF8;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
        p += 3;
        n -= 3;
    } else if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
        enc = UTF16;
        p += 2;
        n -= 2;
    } else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
        enc = UTF16_BE;
        p += 2;
        n -= 2;
    } else if (n && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)p, n, NULL, 0)) {
        enc = ANSI;
    }
    if (enc == UTF8) {
        j->text = (Bytes){ n, false, n + 1, (char *)p };   // the text stays where it was read
        return;
    }
    wchar_t *wide = NULL;
    int wn = 0;
    if (enc == ANSI) {
        wn = MultiByteToWideChar(CP_ACP, 0, (const char *)p, n, NULL, 0);
        wide = ARENA_NEW(&j->arena, wchar_t, (size_t)wn + 1);
        if (!wide || MultiByteToWideChar(CP_ACP, 0, (const char *)p, n, wide, wn) != wn) {
            j->failed = true;
            return;
        }
    } else {
        wn = n / 2;
        wide = ARENA_NEW(&j->arena, wchar_t, (size_t)wn + 1);
        if (!wide) {
            j->failed = true;
            return;
        }
        for (int i = 0; i < wn; i++)
            wide[i] = enc == UTF16 ? (wchar_t)(p[2 * i] | p[2 * i + 1] << 8) : (wchar_t)(p[2 * i + 1] | p[2 * i] << 8);
    }
    int bytes = wn ? WideCharToMultiByte(CP_UTF8, 0, wide, wn, NULL, 0, NULL, NULL) : 0;
    Bytes text;
    if (bytes_in_arena(&j->arena, bytes + 1, &text) != OK ||
        (wn && WideCharToMultiByte(CP_UTF8, 0, wide, wn, text.chars, bytes, NULL, NULL) != bytes)) {
        j->failed = true;
        return;
    }
    text.len = bytes;
    j->text = text;
}

static DWORD WINAPI source_worker(void *arg)
{
    Job *j = arg;
    read_file(j);
    if (!PostMessageW(g_main, WM_APP_SOURCE, 0, (LPARAM)j))
        job_free(j);
    return 0;
}

// ---- Showing ---------------------------------------------------------------

void source_show(const SleepyFunction *f)
{
    if (str_eq(f->name, STR(L"KiFastSystemCallRet"))) {
        request++;
        plain(STR(L" Hint: KiFastSystemCallRet often means the thread was waiting for something else to finish.\n"
                  L" \n"
                  L" Possible causes might be disk I/O, waiting for an event, or maybe just calling Sleep().\n"));
        return;
    }
    if (f->source_file.len == 0 || str_eq(f->source_file, STR(L"[unknown]"))) {
        request++;
        plain(STR(L"[ No source file available for this location. ]"));
        return;
    }
    Job *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (!jobs[i].busy)
            j = &jobs[i];
    if (!j) {
        log_line(STR(L"too many source requests at once"));
        return;
    }
    *j = (Job){ .busy = 1 };
    if (arena_init(&j->arena, (size_t)1 << 30) != OK) {   // room for a 128 MB file and its conversions
        j->busy = 0;
        log_line(STR(L"could not reserve memory for the source file"));
        return;
    }
    if (path_set(&j->path, f->source_file) != OK) {
        job_free(j);
        request++;
        plain(STR(L"[ Could not open the file: its path is too long. ]"));
        return;
    }
    SleepyLines lines = { 0 };
    j->request = ++request;
    j->line = (int)f->source_line;
    if (sleepy_capture_lines(g_capture, f->source_file, &lines) == SLEEPY_OK && lines.count > 0) {
        j->counts = ARENA_NEW(&j->arena, double, lines.count);
        if (j->counts) {
            j->ncounts = lines.count;
            mem_copy(j->counts, lines.samples, (size_t)lines.count * sizeof *j->counts);
        }
    }
    if (have_loaded && str_eq_nocase(path_str(&loaded), path_str(&j->path))) {
        j->known = true;
        j->known_time = loaded_time;
        j->known_size = loaded_size;
    }
    if (!QueueUserWorkItem(source_worker, j, WT_EXECUTELONGFUNCTION))
        job_free(j);
}

// Sets the file's text, lexer and keywords the first time a file replaces a message.
static void use_cpp(void)
{
    if (mode == MODE_CPP)
        return;
    ILexer5 *lexer = CreateLexer("cpp");
    if (!lexer)
        return;
    SCI(SCI_SETILEXER, 0, lexer);
    // Set 0: types and storage and the Microsoft keywords of wx's keywords.txt, 1: control flow.
    SCI(SCI_SETKEYWORDS, 0, "alignas alignof auto bool char class const const_cast constexpr decltype delete double "
                            "dynamic_cast enum explicit extern false float friend inline int long mutable namespace "
                            "new noexcept nullptr operator private protected public register reinterpret_cast "
                            "short signed sizeof static static_assert static_cast struct template this "
                            "thread_local true typedef typeid typename union unsigned using virtual void volatile "
                            "wchar_t __alignof __asm __assume __based __cdecl __declspec __event __except "
                            "__fastcall __finally __forceinline __identifier __if_exists __if_not_exists "
                            "__inline __int8 __int16 __int32 __int64 __interface __leave __m64 __m128 __m128d "
                            "__m128i __multiple_inheritance __noop __raise __single_inheritance __stdcall "
                            "__super __try __uuidof __virtual_inheritance __w64 __wchar_t");
    SCI(SCI_SETKEYWORDS, 1, "break case catch continue default do else for goto if return switch throw try while");
    mode = MODE_CPP;
}

// The worker's answer: the file's text (unless the view already has it), the counts, the markers.
static void apply(Job *j)
{
    bool same_file = have_loaded && str_eq_nocase(path_str(&loaded), path_str(&j->path));
    if (j->failed) {
        BUF(text, PATH_CAP + 64);
        buf_printf(&text, "[ Could not open file '%.*ls'. ]", STR_ARG(path_str(&j->path)));
        plain(buf_str(&text));
        return;
    }
    int first = (int)SCI(SCI_GETFIRSTVISIBLELINE, 0, 0);
    SCI(SCI_SETREADONLY, 0, 0);
    // Cleared while the document is still the old, usually smaller one: the cost follows the line count.
    SCI(SCI_MARGINTEXTCLEARALL, 0, 0);
    SCI(SCI_MARKERDELETEALL, -1, 0);
    if (!j->unchanged) {
        use_cpp();
        SCI(SCI_CLEARALL, 0, 0);
        SCI(SCI_ADDTEXT, j->text.len, j->text.chars);
        SCI(SCI_EMPTYUNDOBUFFER, 0, 0);
        loaded = j->path;
        loaded_time = j->time;
        loaded_size = j->size;
        have_loaded = true;
    }

    // The counts as wx shows them ("%0.2fs " on each line with any); the hot lines are shaded by their
    // share of the hottest line's count.
    int lines = (int)SCI(SCI_GETLINECOUNT, 0, 0);
    double top = 0;
    for (int n = 1; n < j->ncounts; n++)
        if (j->counts[n] > top)
            top = j->counts[n];
    bytes_clear(&widest);
    bytes_put_str(&widest, STR(L"9.99s "));   // fits: the buffer is 32 bytes
    for (int n = 1; n < j->ncounts && n <= lines; n++) {
        if (j->counts[n] == 0)
            continue;
        BUF(wide, 32);
        BYTES(text, 32);
        // A count too large for 32 characters is shown cut off.
        buf_printf(&wide, "%.2fs ", j->counts[n]);
        bytes_put_str(&text, buf_str(&wide));
        if (text.len > widest.len) {
            bytes_clear(&widest);
            bytes_put(&widest, text.chars, text.len);   // same capacity as text
        }
        SCI(SCI_MARGINSETTEXT, n - 1, bytes_cstr(&text));
        SCI(SCI_MARGINSETSTYLE, n - 1, STYLE_SAMPLES);
        double share = j->counts[n] / top;
        if (share >= 0.6)
            SCI(SCI_MARKERADD, n - 1, MARK_HOT2);
        else if (share >= 0.25)
            SCI(SCI_MARKERADD, n - 1, MARK_HOT1);
    }
    if (j->line >= 1 && j->line <= lines)
        SCI(SCI_MARKERADD, j->line - 1, MARK_FOCUS);
    widths();

    // The same line of the same file stays where the user scrolled it (a reload keeps the scroll position).
    if (!(same_file && shown_line == j->line)) {
        centre(j->line);
        shown_line = j->line;
    } else if (!j->unchanged) {
        SCI(SCI_GOTOLINE, j->line > 0 ? j->line - 1 : 0, 0);
        SCI(SCI_SETFIRSTVISIBLELINE, first, 0);
    }
    SCI(SCI_SETREADONLY, 1, 0);
}

// Scintilla's notifications arrive as WM_NOTIFY (SCN_*) and WM_COMMAND (SCEN_*) sent to the parent.
// They are sent, not posted, so they are answered here on the spot and never deferred.
int source_common(Msg *m)
{
    switch (m->msg) {
    case WM_NOTIFY:
        if (!view || ((NMHDR *)m->lp)->hwndFrom != view)
            return 0;
        const SCNotification *n = (const SCNotification *)m->lp;
        // As wx: the status bar has the caret's line; not over a job's progress there.
        if (n->nmhdr.code == SCN_UPDATEUI && (n->updated & SC_UPDATE_SELECTION) && have_loaded && !g_job_active) {
            BUF(line, 32);
            buf_printf(&line, "Line %d", (int)SCI(SCI_LINEFROMPOSITION, SCI(SCI_GETCURRENTPOS, 0, 0), 0) + 1);
            status_detail(buf_str(&line));
        }
        ui_reply(m, 0);
        return 1;
    case WM_COMMAND:
        return view && (HWND)m->lp == view;
    case WM_APP_SOURCE: {
        Job *j = (Job *)m->lp;
        if (j->request == request) {
            apply(j);
            g_source_applied++;
        }
        job_free(j);
        ui_reply(m, 0);
        return 1;
    }
    }
    return 0;
}
