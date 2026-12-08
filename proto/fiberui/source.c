// Source view on Scintilla + Lexilla (linked statically). Everything goes through SCI_* messages,
// by the direct function on the UI thread; other threads must use SendMessageW.
#include "source.h"

volatile int g_source_notes;
static HWND view;
static SciFnDirect direct;
static sptr_t direct_ptr;
#define SCI(msg, w, l) direct(direct_ptr, (msg), (uptr_t)(w), (sptr_t)(l))

enum { STYLE_SAMPLES = STYLE_LASTPREDEFINED + 1 };   // the sample counts in the text margin

typedef struct {
    COLORREF bg, fg, comment, number, keyword, control, string, preproc, op, ident, type, escape,
             linenum, sel, sel_off, caret, caretline, hot1, hot2;
} Palette;

// VS Code Dark Modern (dark_modern.json, over dark_plus.json and dark_vs.json). Keys, in field order:
// editor.background, editor.foreground; token scopes comment, constant.numeric, storage.type / keyword,
// keyword.control, string, meta.preprocessor, keyword.operator, variable, entity.name.type,
// constant.character.escape; editorLineNumber.foreground, editor.selectionBackground (built-in default),
// editor.inactiveSelectionBackground, editorCursor.foreground (default), editor.lineHighlightBorder (default),
// editor.findMatchBackground, editorGutter.deletedBackground.
static const Palette dark_modern = {
    RGB(0x1F, 0x1F, 0x1F), RGB(0xCC, 0xCC, 0xCC), RGB(0x6A, 0x99, 0x55), RGB(0xB5, 0xCE, 0xA8),
    RGB(0x56, 0x9C, 0xD6), RGB(0xC5, 0x86, 0xC0), RGB(0xCE, 0x91, 0x78), RGB(0x56, 0x9C, 0xD6),
    RGB(0xD4, 0xD4, 0xD4), RGB(0x9C, 0xDC, 0xFE), RGB(0x4E, 0xC9, 0xB0), RGB(0xD7, 0xBA, 0x7D),
    RGB(0x6E, 0x76, 0x81), RGB(0x26, 0x4F, 0x78), RGB(0x3A, 0x3D, 0x41), RGB(0xAE, 0xAF, 0xAD),
    RGB(0x28, 0x28, 0x28), RGB(0x9E, 0x6A, 0x03), RGB(0xF8, 0x51, 0x49),
};

// VS Code Light Modern (light_modern.json, over light_plus.json and light_vs.json), same keys; the hot
// level 1 is editorWarning.foreground (default) since Light Modern sets no findMatchBackground.
static const Palette light_modern = {
    RGB(0xFF, 0xFF, 0xFF), RGB(0x3B, 0x3B, 0x3B), RGB(0x00, 0x80, 0x00), RGB(0x09, 0x86, 0x58),
    RGB(0x00, 0x00, 0xFF), RGB(0xAF, 0x00, 0xDB), RGB(0xA3, 0x15, 0x15), RGB(0x00, 0x00, 0xFF),
    RGB(0x00, 0x00, 0x00), RGB(0x00, 0x10, 0x80), RGB(0x26, 0x7F, 0x99), RGB(0xEE, 0x00, 0x00),
    RGB(0x6E, 0x76, 0x81), RGB(0xAD, 0xD6, 0xFF), RGB(0xE5, 0xEB, 0xF1), RGB(0x00, 0x00, 0x00),
    RGB(0xEE, 0xEE, 0xEE), RGB(0xBF, 0x88, 0x03), RGB(0xF8, 0x51, 0x49),
};

Err source_create(HWND parent, int id, HWND *out)
{
    static int registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered && !Scintilla_RegisterClasses(inst))
        return ERR_WIN32;
    registered = 1;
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
    SCI(SCI_SETTABWIDTH, 4, 0);
    SCI(SCI_SETSCROLLWIDTH, 1, 0);
    SCI(SCI_SETSCROLLWIDTHTRACKING, 1, 0);
    SCI(SCI_SETMARGINS, 2, 0);
    SCI(SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
    SCI(SCI_SETMARGINTYPEN, 1, SC_MARGIN_RTEXT);
    SCI(SCI_SETMARGINMASKN, 1, 3);   // background markers are only drawn if some margin's mask has them
    SCI(SCI_SETCARETLINEVISIBLE, 1, 0);
    SCI(SCI_MARKERDEFINE, 0, SC_MARK_BACKGROUND);
    SCI(SCI_MARKERDEFINE, 1, SC_MARK_BACKGROUND);
    *out = h;
    return OK;
}

Err source_load(const Path *file)
{
    HANDLE f DEFER(defer_close_handle) = CreateFileW(file->chars, GENERIC_READ, FILE_SHARE_READ, NULL,
                                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return ERR_IO;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f, &size) || size.QuadPart > (1 << 26))
        return ERR_IO;
    char *text DEFER(defer_free) = malloc((size_t)size.QuadPart + 1);
    DWORD got;
    if (!text || !ReadFile(f, text, (DWORD)size.QuadPart, &got, NULL) || got != size.QuadPart)
        return ERR_IO;

    ILexer5 *lexer = CreateLexer("cpp");
    if (!lexer)
        return ERR_LEXER;
    SCI(SCI_SETREADONLY, 0, 0);
    SCI(SCI_CLEARALL, 0, 0);
    SCI(SCI_MARGINTEXTCLEARALL, 0, 0);
    SCI(SCI_MARKERDELETEALL, -1, 0);
    SCI(SCI_ADDTEXT, got, text);
    SCI(SCI_SETILEXER, 0, lexer);
    // Set 0: types and storage, 1: control flow, 3: our own type names (Scintilla's "global classes").
    SCI(SCI_SETKEYWORDS, 0, "alignas alignof auto bool char const constexpr double enum extern false float "
                            "inline int long nullptr register restrict short signed sizeof static "
                            "static_assert struct true typedef typeof union unsigned void volatile");
    SCI(SCI_SETKEYWORDS, 1, "break case continue default do else for goto if return switch while");
    SCI(SCI_SETKEYWORDS, 3, "HWND HDC HBITMAP HFONT HBRUSH HANDLE HINSTANCE HMENU HACCEL HMODULE LRESULT LPARAM "
                            "WPARAM COLORREF RECT POINT MSG BOOL DWORD UINT LONG INT_PTR UINT_PTR LONG_PTR "
                            "FILE size_t wchar_t Str Err Msg Want Wants Page Paint Selected Group Path Fiber "
                            "Palette ILexer5 SciFnDirect sptr_t uptr_t");
    int lines = (int)SCI(SCI_GETLINECOUNT, 0, 0);
    for (int i = 0; i < lines; i++) {
        int n = source_fake_count(i + 1);
        if (n == 0)
            continue;
        char digits[16];
        snprintf(digits, sizeof digits, "%d", n);
        SCI(SCI_MARGINSETTEXT, i, digits);
        SCI(SCI_MARGINSETSTYLE, i, STYLE_SAMPLES);
        if (n >= HOT2)
            SCI(SCI_MARKERADD, i, 1);
        else if (n >= HOT1)
            SCI(SCI_MARKERADD, i, 0);
    }
    SCI(SCI_COLOURISE, 0, -1);
    SCI(SCI_EMPTYUNDOBUFFER, 0, 0);
    SCI(SCI_GOTOPOS, 0, 0);
    SCI(SCI_SETREADONLY, 1, 0);
    return OK;
}

void source_theme(int dark)
{
    const Palette *p = dark ? &dark_modern : &light_modern;
    SetWindowTheme(view, dark ? L"DarkMode_Explorer" : NULL, NULL);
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
    SCI(SCI_STYLESETFORE, STYLE_SAMPLES, p->fg);
    SCI(SCI_STYLESETBACK, STYLE_SAMPLES, p->bg);

    SCI(SCI_SETMARGINBACKN, 0, p->bg);
    SCI(SCI_SETMARGINBACKN, 1, p->bg);
    SCI(SCI_SETMARGINWIDTHN, 0, SCI(SCI_TEXTWIDTH, STYLE_LINENUMBER, "99999") + S(6));
    SCI(SCI_SETMARGINWIDTHN, 1, SCI(SCI_TEXTWIDTH, STYLE_SAMPLES, "99999") + S(10));
    SCI(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK, p->sel | 0xFF000000);
    SCI(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_INACTIVE_BACK, p->sel_off | 0xFF000000);
    SCI(SCI_SETCARETFORE, p->caret, 0);
    SCI(SCI_SETCARETLINEBACK, p->caretline, 0);
    // In the text area the alpha comes from SCI_MARKERSETALPHA, which also resets the layer.
    SCI(SCI_MARKERSETBACK, 0, p->hot1);
    SCI(SCI_MARKERSETBACK, 1, p->hot2);
    SCI(SCI_MARKERSETALPHA, 0, 0x50);
    SCI(SCI_MARKERSETALPHA, 1, 0x70);
    SCI(SCI_MARKERSETLAYER, 0, SC_LAYER_UNDER_TEXT);
    SCI(SCI_MARKERSETLAYER, 1, SC_LAYER_UNDER_TEXT);
}

void source_goto(int line)
{
    int count = (int)SCI(SCI_GETLINECOUNT, 0, 0);
    int l0 = line < 1 ? 0 : line > count ? count - 1 : line - 1;
    SCI(SCI_GOTOLINE, l0, 0);
    int first = l0 - (int)SCI(SCI_LINESONSCREEN, 0, 0) / 2;
    SCI(SCI_SETFIRSTVISIBLELINE, first < 0 ? 0 : first, 0);
}

int source_fake_count(int line)
{
    unsigned h = (unsigned)line * 2654435761u >> 13;
    return h % 3 == 0 ? 0 : (int)(h % 5000) + 1;
}

// Scintilla's notifications arrive as WM_NOTIFY (SCN_*) and WM_COMMAND (SCEN_*) sent to the parent.
// They are sent, not posted, so they are answered here on the spot and never deferred.
int source_common(Msg *m)
{
    switch (m->msg) {
    case WM_NOTIFY:
        if (!view || ((NMHDR *)m->lp)->hwndFrom != view)
            return 0;
        g_source_notes++;
        ui_reply(m, 0);
        return 1;
    case WM_COMMAND:
        if (!view || (HWND)m->lp != view)
            return 0;
        g_source_notes++;
        return 1;
    case WM_APP_GOTO:
        source_goto((int)m->wp);
        ui_reply(m, 0);
        return 1;
    }
    return 0;
}
