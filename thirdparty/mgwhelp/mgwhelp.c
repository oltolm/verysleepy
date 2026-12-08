/*
 * Copyright 2002-2013 Jose Fonseca
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

// The dbghelp functions mgwhelp answers itself, from DWARF and the PE symbol table, before
// dbghelp's own; mgwhelp64.def forwards the rest.

#include <windows.h>
#include <limits.h>

#include "mgwhelp.h"

#include "modules.h"
#include "text.h"

// The file name the last line function returned, wide and narrow.
static Arena line_w, line_a;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)instance;
    if (reason == DLL_PROCESS_ATTACH) {
        if (modules_init() != OK || arena_init(&line_w, 1 << 20) != OK || arena_init(&line_a, 1 << 20) != OK)
            return FALSE;
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        // At process exit they go with the process.
        arena_release(&line_a);
        arena_release(&line_w);
        modules_release();
        scratch_shutdown();
    }
    return TRUE;
}

BOOL WINAPI MgwSymInitialize(HANDLE hProcess, PCSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret = SymInitialize(hProcess, UserSearchPath, fInvadeProcess);
    if (ret)
        process_add(hProcess);
    return ret;
}

BOOL WINAPI MgwSymInitializeW(HANDLE hProcess, PCWSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret = SymInitializeW(hProcess, UserSearchPath, fInvadeProcess);
    if (ret)
        process_add(hProcess);
    return ret;
}

DWORD WINAPI MgwSymSetOptions(DWORD SymOptions)
{
    return SymSetOptions(SymOptions);
}

DWORD64 WINAPI MgwSymLoadModuleEx(HANDLE hProcess, HANDLE hFile, PCSTR ImageName, PCSTR ModuleName,
    DWORD64 BaseOfDll, DWORD DllSize, PMODLOAD_DATA Data, DWORD Flags)
{
    DWORD64 ret = SymLoadModuleEx(hProcess, hFile, ImageName, ModuleName, BaseOfDll, DllSize, Data, Flags);
    // Callers check GetLastError() when ret is 0.
    DWORD last_error = GetLastError();

    if (BaseOfDll) {
        Path name;
        const wchar_t *name_w = NULL;
        int n = ImageName ? MultiByteToWideChar(CP_ACP, 0, ImageName, -1, name.chars, PATH_CAP) : 0;
        if (n > 0) {
            name.len = n - 1;
            name_w = path_cstr(&name);
        }
        module_load(hProcess, hFile, name_w, BaseOfDll);
    }

    SetLastError(last_error);
    return ret;
}

DWORD64 WINAPI MgwSymLoadModuleExW(HANDLE hProcess, HANDLE hFile, PCWSTR ImageName, PCWSTR ModuleName,
    DWORD64 BaseOfDll, DWORD DllSize, PMODLOAD_DATA Data, DWORD Flags)
{
    DWORD64 ret = SymLoadModuleExW(hProcess, hFile, ImageName, ModuleName, BaseOfDll, DllSize, Data, Flags);
    // Callers check GetLastError() when ret is 0.
    DWORD last_error = GetLastError();

    if (BaseOfDll)
        module_load(hProcess, hFile, ImageName, BaseOfDll);

    SetLastError(last_error);
    return ret;
}

BOOL WINAPI MgwSymUnloadModule64(HANDLE hProcess, DWORD64 BaseOfDll)
{
    module_unload(hProcess, BaseOfDll);
    return SymUnloadModule64(hProcess, BaseOfDll);
}

BOOL WINAPI MgwSymUnloadModule(HANDLE hProcess, DWORD BaseOfDll)
{
    return MgwSymUnloadModule64(hProcess, BaseOfDll);
}

static void symbol_w_to_a(SYMBOL_INFOW *w, SYMBOL_INFO *a)
{
    // Everything but the name, which is converted.
    a->TypeIndex = w->TypeIndex;
    a->info = w->info;   // "Index" in the Windows SDK
    a->Size = w->Size;
    a->ModBase = w->ModBase;
    a->Flags = w->Flags;
    a->Value = w->Value;
    a->Address = w->Address;
    a->Register = w->Register;
    a->Scope = w->Scope;
    a->Tag = w->Tag;

    // NameLen, as dbghelp's, does not count the terminator. A name too long for the buffer is
    // cut short, and still terminated.
    SCRATCH(scratch);
    int len = 0;
    const char *name = scratch_begin(NULL, 0, &scratch) == OK ? to_narrow(scratch.arena, CP_ACP, w->Name, &len) : NULL;
    a->NameLen = copy_truncated_a(name ? name : "", len, a->Name, a->MaxNameLen);
}

// From cvconst.h's SymTagEnum, which mingw-w64 doesn't provide.
#define MGW_SYMTAG_FUNCTION 5
#define MGW_SYMTAG_PUBLIC_SYMBOL 10

// Fills in a symbol mgwhelp resolved itself, with its name in code_page, and NameLen without the
// terminator, as dbghelp does.
static void symbol_set_w(SYMBOL_INFOW *symbol, DWORD64 mod_base, DWORD64 address, ULONG tag, UINT code_page,
    const char *name)
{
    symbol->TypeIndex = 0;
    symbol->Reserved[0] = 0;
    symbol->Reserved[1] = 0;
    symbol->info = 0;   // "Index" in the Windows SDK
    symbol->Size = 0;
    symbol->ModBase = mod_base;
    symbol->Flags = 0;
    symbol->Value = 0;
    symbol->Address = address;
    symbol->Register = 0;
    symbol->Scope = 0;
    symbol->Tag = tag;

    SCRATCH(scratch);
    int len = 0;
    const wchar_t *w = scratch_begin(NULL, 0, &scratch) == OK ? to_wide(scratch.arena, code_page, name, &len) : NULL;
    symbol->NameLen = copy_truncated_w(w ? w : L"", len, symbol->Name, symbol->MaxNameLen);
}

// https://msdn.microsoft.com/en-us/library/windows/desktop/ms681330.aspx states that
// SymGetLineFromAddrW64 "returns a pointer to a buffer that may be reused by another function"
// and that callers should be "sure to copy the data returned to another buffer immediately",
// so the file name lives until the next line call.
static void line_w_to_a(IMAGEHLP_LINEW64 *w, IMAGEHLP_LINE64 *a)
{
    arena_reset(&line_a, 0);
    int len = 0;
    a->Key = w->Key;
    a->FileName = to_narrow(&line_a, CP_ACP, w->FileName, &len);
    a->LineNumber = w->LineNumber;
    a->Address = w->Address;
}

BOOL WINAPI MgwSymFromAddr(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFO Symbol)
{
    // The wide function, into a zeroed buffer with room for as many characters as the caller's;
    // the other fields, such as Flags, which tells symbols merely derived from DLL exports, too.
    SCRATCH(scratch);
    ULONG max = Symbol->MaxNameLen;
    SYMBOL_INFOW *w = scratch_begin(NULL, 0, &scratch) == OK
        ? arena_push(scratch.arena, sizeof(SYMBOL_INFOW) + (size_t)max * sizeof(WCHAR), _Alignof(SYMBOL_INFOW))
        : NULL;
    if (!w) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    w->SizeOfStruct = sizeof *w;
    w->MaxNameLen = max;
    if (!MgwSymFromAddrW(hProcess, Address, Displacement, w))
        return FALSE;
    symbol_w_to_a(w, Symbol);
    return TRUE;
}

BOOL WINAPI MgwSymGetLineFromAddr64(HANDLE hProcess, DWORD64 dwAddr, PDWORD pdwDisplacement, PIMAGEHLP_LINE64 Line)
{
    IMAGEHLP_LINEW64 w = { .SizeOfStruct = sizeof w };
    if (!MgwSymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, &w))
        return FALSE;
    line_w_to_a(&w, Line);
    return TRUE;
}

BOOL WINAPI MgwSymFromInlineContext(HANDLE hProcess, DWORD64 Address, ULONG InlineContext, PDWORD64 Displacement,
    PSYMBOL_INFO Symbol)
{
    // As MgwSymFromAddr.
    SCRATCH(scratch);
    ULONG max = Symbol->MaxNameLen;
    SYMBOL_INFOW *w = scratch_begin(NULL, 0, &scratch) == OK
        ? arena_push(scratch.arena, sizeof(SYMBOL_INFOW) + (size_t)max * sizeof(WCHAR), _Alignof(SYMBOL_INFOW))
        : NULL;
    if (!w) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    w->SizeOfStruct = sizeof *w;
    w->MaxNameLen = max;
    if (!MgwSymFromInlineContextW(hProcess, Address, InlineContext, Displacement, w))
        return FALSE;
    symbol_w_to_a(w, Symbol);
    return TRUE;
}

BOOL WINAPI MgwSymGetLineFromInlineContext(HANDLE hProcess, DWORD64 dwAddr, ULONG InlineContext,
    DWORD64 qwModuleBaseAddress, PDWORD pdwDisplacement, PIMAGEHLP_LINE64 Line)
{
    IMAGEHLP_LINEW64 w = { .SizeOfStruct = sizeof w };
    if (!MgwSymGetLineFromInlineContextW(hProcess, dwAddr, InlineContext, qwModuleBaseAddress, pdwDisplacement, &w))
        return FALSE;
    line_w_to_a(&w, Line);
    return TRUE;
}

DWORD WINAPI MgwUnDecorateSymbolName(PCSTR DecoratedName, PSTR UnDecoratedName, DWORD UndecoratedLength, DWORD Flags)
{
    if (UndecoratedLength == 0)
        return 0;

    // No character takes less than a byte, so whatever fits the caller's buffer fits in as many
    // UTF-16 characters.
    SCRATCH(scratch);
    if (scratch_begin(NULL, 0, &scratch) != OK)
        return 0;
    int len = 0;
    wchar_t *undecorated = ARENA_NEW(scratch.arena, wchar_t, UndecoratedLength);
    const wchar_t *decorated = to_wide(scratch.arena, CP_ACP, DecoratedName, &len);
    if (!undecorated || !decorated)
        return 0;
    if (MgwUnDecorateSymbolNameW(decorated, undecorated, UndecoratedLength, Flags) == 0)
        return 0;
    const char *a = to_narrow(scratch.arena, CP_ACP, undecorated, &len);
    return a ? copy_truncated_a(a, len, UnDecoratedName, UndecoratedLength) : 0;
}

BOOL WINAPI MgwSymCleanup(HANDLE hProcess)
{
    process_remove(hProcess);
    return SymCleanup(hProcess);
}

// Inline frame contexts. The Windows SDK lays them out as { BYTE FrameId; BYTE FrameType; WORD
// FrameSignature; }, but mingw-w64's dbghelp.h doesn't define that. For DWARF modules the frame
// id is the index into the lookup's frames, so callers can increment the context to walk out
// from the innermost inlined function.
#define MGW_STACK_FRAME_TYPE_INLINE 0x02

static inline bool is_inline_context(ULONG context)
{
    return ((context >> 8) & 0xff) == MGW_STACK_FRAME_TYPE_INLINE;
}

static inline DWORD inline_context_frame_index(ULONG context)
{
    return context & 0xff;
}

static inline ULONG make_inline_context(DWORD frame_index)
{
    return (MGW_STACK_FRAME_TYPE_INLINE << 8) | frame_index;
}

static BOOL dwarf_fill_symbol(const DwarfFrame *frame, DWORD64 mod_base, DWORD64 address, PDWORD64 displacement,
    PSYMBOL_INFOW symbol)
{
    if (!frame->function[0])
        return FALSE;

    SCRATCH(scratch);
    const char *name = frame->function;
    if ((SymGetOptions() & SYMOPT_UNDNAME) && scratch_begin(NULL, 0, &scratch) == OK) {
        const char *demangled = demangle(scratch.arena, name, UNDNAME_NAME_ONLY);
        if (demangled)
            name = demangled;
    }
    symbol_set_w(symbol, mod_base, address - frame->offset_addr, MGW_SYMTAG_FUNCTION, CP_UTF8, name);
    if (displacement)
        *displacement = frame->offset_addr;
    return TRUE;
}

static BOOL dwarf_fill_line(const DwarfFrame *frame, DWORD64 address, PDWORD displacement, PIMAGEHLP_LINEW64 line)
{
    if (!frame->file[0])
        return FALSE;

    // See line_w_to_a on why this lives until the next line call.
    arena_reset(&line_w, 0);
    Str file = str_from_win32(frame->file, INT_MAX);
    wchar_t *copy = ARENA_NEW(&line_w, wchar_t, file.len + 1);
    if (!copy)
        return FALSE;
    mem_copy(copy, file.chars, (size_t)file.len * sizeof(wchar_t));
    line->Key = NULL;
    line->FileName = copy;
    line->LineNumber = frame->line;
    line->Address = address - frame->line_offset_addr;

    if (displacement)
        *displacement = (DWORD)frame->line_offset_addr;
    return TRUE;
}

BOOL WINAPI MgwSymFromAddrW(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFOW Symbol)
{
    DWORD options = SymGetOptions();

    const Lookup *l = lookup_address(hProcess, Address);
    // DWARF symbols first, since modules without .debug_aranges are supported.
    if (l->frames.count && dwarf_fill_symbol(&array_top(&l->frames), l->module_base, Address, Displacement, Symbol))
        return TRUE;

    if (l->module) {
        const char *found;
        int found_len;
        DWORD64 symbol_displacement = 0;
        if (lookup_pe_symbol(l, &found, &found_len, &symbol_displacement)) {
            SCRATCH(scratch);
            char *name = scratch_begin(NULL, 0, &scratch) == OK ? ARENA_NEW(scratch.arena, char, found_len + 1) : NULL;
            if (!name) {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }
            mem_copy(name, found, (size_t)found_len);
            const char *demangled = options & SYMOPT_UNDNAME ? demangle(scratch.arena, name, UNDNAME_NAME_ONLY) : NULL;
            symbol_set_w(Symbol, l->module_base, Address - symbol_displacement, MGW_SYMTAG_PUBLIC_SYMBOL, CP_ACP,
                demangled ? demangled : name);
            if (Displacement)
                *Displacement = symbol_displacement;
            return TRUE;
        }
    }

    return SymFromAddrW(hProcess, Address, Displacement, Symbol);
}

BOOL WINAPI MgwSymGetLineFromAddrW64(HANDLE hProcess, DWORD64 dwAddr, PDWORD pdwDisplacement, PIMAGEHLP_LINEW64 Line)
{
    const DwarfFrames *frames = &lookup_address(hProcess, dwAddr)->frames;
    if (frames->count && dwarf_fill_line(&array_top(frames), dwAddr, pdwDisplacement, Line))
        return TRUE;

    return SymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, Line);
}

DWORD WINAPI MgwUnDecorateSymbolNameW(PCWSTR DecoratedName, PWSTR UnDecoratedName, DWORD UndecoratedLength,
    DWORD Flags)
{
    SCRATCH(scratch);
    int len = 0;
    const char *decorated = scratch_begin(NULL, 0, &scratch) == OK
        ? to_narrow(scratch.arena, CP_UTF8, DecoratedName, &len)
        : NULL;
    const char *demangled = decorated ? demangle(scratch.arena, decorated, Flags) : NULL;
    if (demangled) {
        // Like dbghelp, the length without the terminator.
        const wchar_t *w = to_wide(scratch.arena, CP_UTF8, demangled, &len);
        return w ? copy_truncated_w(w, len, UnDecoratedName, UndecoratedLength) : 0;
    }

    return UnDecorateSymbolNameW(DecoratedName, UnDecoratedName, UndecoratedLength, Flags);
}

DWORD WINAPI MgwSymAddrIncludeInlineTrace(HANDLE hProcess, DWORD64 Address)
{
    const DwarfFrames *frames = &lookup_address(hProcess, Address)->frames;
    if (frames->count)
        return (DWORD)frames->count - 1;

    return SymAddrIncludeInlineTrace(hProcess, Address);
}

BOOL WINAPI MgwSymQueryInlineTrace(HANDLE hProcess, DWORD64 StartAddress, DWORD StartContext,
    DWORD64 StartRetAddress, DWORD64 CurAddress, LPDWORD CurContext, LPDWORD CurFrameIndex)
{
    const DwarfFrames *frames = &lookup_address(hProcess, CurAddress)->frames;
    if (frames->count) {
        DWORD inline_count = (DWORD)frames->count - 1;
        if (inline_count == 0) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        // Keep the start context's frame when it refers to the same address.
        DWORD frame_index = 0;
        if (CurAddress == StartAddress && is_inline_context(StartContext)
            && inline_context_frame_index(StartContext) < inline_count)
            frame_index = inline_context_frame_index(StartContext);

        *CurContext = make_inline_context(frame_index);
        *CurFrameIndex = frame_index;
        return TRUE;
    }

    return SymQueryInlineTrace(hProcess, StartAddress, StartContext, StartRetAddress, CurAddress, CurContext,
        CurFrameIndex);
}

BOOL WINAPI MgwSymFromInlineContextW(HANDLE hProcess, DWORD64 Address, ULONG InlineContext, PDWORD64 Displacement,
    PSYMBOL_INFOW Symbol)
{
    if (!is_inline_context(InlineContext))
        return MgwSymFromAddrW(hProcess, Address, Displacement, Symbol);

    const Lookup *l = lookup_address(hProcess, Address);
    if (l->frames.count) {
        DWORD frame_index = inline_context_frame_index(InlineContext);
        if (frame_index >= (DWORD)l->frames.count - 1) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return dwarf_fill_symbol(&l->frames.items[frame_index], l->module_base, Address, Displacement, Symbol);
    }

    return SymFromInlineContextW(hProcess, Address, InlineContext, Displacement, Symbol);
}

BOOL WINAPI MgwSymGetLineFromInlineContextW(HANDLE hProcess, DWORD64 dwAddr, ULONG InlineContext,
    DWORD64 qwModuleBaseAddress, PDWORD pdwDisplacement, PIMAGEHLP_LINEW64 Line)
{
    if (!is_inline_context(InlineContext))
        return MgwSymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, Line);

    const DwarfFrames *frames = &lookup_address(hProcess, dwAddr)->frames;
    if (frames->count) {
        DWORD frame_index = inline_context_frame_index(InlineContext);
        if (frame_index >= (DWORD)frames->count - 1) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return dwarf_fill_line(&frames->items[frame_index], dwAddr, pdwDisplacement, Line);
    }

    return SymGetLineFromInlineContextW(hProcess, dwAddr, InlineContext, qwModuleBaseAddress, pdwDisplacement,
        Line);
}
