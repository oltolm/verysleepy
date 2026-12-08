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

#include <windows.h>
#include <psapi.h>
#include <limits.h>

#include "mgwhelp.h"

#include "libdwarf.h"
#include "dwarfstack.h"
#include "demangle.h"

#include "dwarf_pe.h"
#include "dwarf_find.h"

#include "base.h"

#define OUTPUT_DEBUG(fmt, ...) \
    do { BUF(msg_, 512); buf_printf(&msg_, "MGWHELP: " fmt "\n" __VA_OPT__(,) __VA_ARGS__); \
        OutputDebugStringW(buf_cstr(&msg_)); } while (0)

typedef struct Module {
    Link link;
    DWORD64 base;
    Path image_name;   // terminated

    // NULL if the image couldn't be opened, or isn't a valid PE image.
    BYTE *file_base;
    SIZE_T file_size;
    IMAGE_NT_HEADERS *nt;

    DWORD64 image_base_vma;

    // DWARF is only read on the first lookup that needs it.
    bool dwarf_loaded;
    Dwarf_Debug dbg;
    dwst_module *dwarf;
} Module;

// The result of an address lookup. Callers walking inline frames query the same address several
// times in a row, so the last one is kept.
typedef struct Lookup {
    bool valid;
    DWORD64 address;
    Module *module;
    DWORD64 offset;
    DwarfFrames frames;
} Lookup;

typedef struct Process {
    Link link;
    HANDLE handle;
    Arena arena;          // the modules
    Pool module_pool;
    Link modules;
    Arena lookup_arena;   // the last lookup's frames
    Lookup last_lookup;
} Process;

static Arena process_arena;
static Pool process_pool;
static Link processes = { &processes, &processes };
// Conversions, demangling, and the wide calls the narrow functions make.
static Arena scratch;
// The file name the last line function returned, wide and narrow.
static Arena line_w, line_a;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)instance;
    if (reason == DLL_PROCESS_ATTACH) {
        if (arena_init(&process_arena, 1 << 20) != OK || arena_init(&scratch, 64 << 20) != OK
            || arena_init(&line_w, 1 << 20) != OK || arena_init(&line_a, 1 << 20) != OK)
            return FALSE;
        pool_init(&process_pool, &process_arena, sizeof(Process));
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        // At process exit they go with the process.
        arena_release(&line_a);
        arena_release(&line_w);
        arena_release(&scratch);
        arena_release(&process_arena);
    }
    return TRUE;
}

// From the file mapping, not memory: the ImageBase in memory changes.
static DWORD64 pe_image_base(IMAGE_NT_HEADERS *nt)
{
    switch (nt->OptionalHeader.Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        return ((IMAGE_OPTIONAL_HEADER32 *)&nt->OptionalHeader)->ImageBase;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        return ((IMAGE_OPTIONAL_HEADER64 *)&nt->OptionalHeader)->ImageBase;
    default:
        return 0;
    }
}

// The nearest function symbol at or below addr in the PE symbol table, which MinGW linkers fill
// also for code without DWARF. name points into the image and is not terminated.
// - https://msdn.microsoft.com/en-gb/library/ms809762.aspx
// - http://go.microsoft.com/fwlink/p/?linkid=84140
static bool pe_find_symbol(Module *m, DWORD64 addr, const char **name, int *name_len, DWORD64 *displacement)
{
    IMAGE_NT_HEADERS *nt = m->nt;
    PeSymbolTable table;
    if (!mgwhelp_pe_symbol_table(m->file_base, m->file_size, nt, &table)) {
        if (nt->FileHeader.PointerToSymbolTable != 0)
            OUTPUT_DEBUG("%ls - symbol table extends beyond image size", path_cstr(&m->image_name));
        return false;
    }

    IMAGE_SECTION_HEADER *sections = IMAGE_FIRST_SECTION(nt);
    WORD section_count = nt->FileHeader.NumberOfSections;
    DWORD64 image_base = pe_image_base(nt);
    bool underscore = nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC;

    *displacement = ~(DWORD64)0;
    bool found = false;
    for (DWORD i = 0; i < table.count; i += 1 + table.symbols[i].NumberOfAuxSymbols) {
        IMAGE_SYMBOL *sym = &table.symbols[i];
        if (!ISFCN(sym->Type))
            continue;
        DWORD64 sym_addr = sym->Value;
        SHORT section = sym->SectionNumber;
        if (section > section_count)
            continue;
        if (section > 0)
            sym_addr += image_base + sections[section - 1].VirtualAddress;

        const char *s;
        int len = 0;
        if (sym->N.Name.Short != 0) {
            s = (const char *)sym->N.ShortName;
            while (len < IMAGE_SIZEOF_SHORT_NAME && s[len])
                len++;
        } else {
            s = mgwhelp_pe_string(&table, sym->N.Name.Long);
            if (!s)
                continue;
            while (s[len])
                len++;
        }
        if (underscore && len > 0 && s[0] == '_') {
            s++;
            len--;
        }

        if (sym_addr <= addr && (len == 0 || s[0] != '.') && addr - sym_addr < *displacement) {
            *name = s;
            *name_len = len;
            *displacement = addr - sym_addr;
            found = true;
            if (*displacement == 0)
                break;
        }
    }
    return found;
}

// s, terminated, in UTF-16 in the arena, terminated; empty when it does not convert, NULL when
// the arena is full.
static wchar_t *to_wide(Arena *a, UINT code_page, const char *s, int *len)
{
    int n = MultiByteToWideChar(code_page, 0, s, -1, NULL, 0);
    wchar_t *w = ARENA_NEW(a, wchar_t, n > 0 ? n : 1);
    if (!w)
        return NULL;
    *len = n > 0 && MultiByteToWideChar(code_page, 0, s, -1, w, n) == n ? n - 1 : 0;
    w[*len] = 0;
    return w;
}

static char *to_narrow(Arena *a, UINT code_page, const wchar_t *s, int *len)
{
    int n = WideCharToMultiByte(code_page, 0, s, -1, NULL, 0, NULL, NULL);
    char *c = ARENA_NEW(a, char, n > 0 ? n : 1);
    if (!c)
        return NULL;
    *len = n > 0 && WideCharToMultiByte(code_page, 0, s, -1, c, n, NULL, NULL) == n ? n - 1 : 0;
    c[*len] = 0;
    return c;
}

// s copied to dst, cut short to fit cch characters with the terminator; the count copied,
// without the terminator.
static ULONG copy_truncated_w(const wchar_t *s, int len, wchar_t *dst, size_t cch)
{
    if (cch == 0)
        return 0;
    size_t n = (size_t)len < cch - 1 ? (size_t)len : cch - 1;
    // Don't split a UTF-16 surrogate pair.
    if (n > 0 && n < (size_t)len && s[n - 1] >= 0xd800 && s[n - 1] <= 0xdbff)
        --n;
    mem_copy(dst, s, n * sizeof *dst);
    dst[n] = 0;
    return (ULONG)n;
}

static ULONG copy_truncated_a(const char *s, int len, char *dst, size_t cch)
{
    if (cch == 0)
        return 0;
    size_t n = (size_t)len < cch - 1 ? (size_t)len : cch - 1;
    mem_copy(dst, s, n);
    dst[n] = 0;
    return (ULONG)n;
}

static Module *module_create(Process *process, HANDLE file, const wchar_t *image_name, DWORD64 base)
{
    Module *m = pool_get(&process->module_pool);
    if (!m)
        return NULL;
    m->base = base;
    // Remembered even without symbols, so that lookups don't retry opening it every time.
    list_push_front(&process->modules, &m->link);

    HANDLE own_file DEFER(defer_close_handle) = NULL;
    if (image_name) {
        if (path_set(&m->image_name, str_from_win32(image_name, PATH_CAP)) != OK) {
            OUTPUT_DEBUG("could not determine module name");
            return m;
        }
    } else {
        // SymGetModuleInfo64 is not reliable for this, as explained in
        // https://msdn.microsoft.com/en-us/library/windows/desktop/ms681336.aspx
        DWORD n = GetModuleFileNameExW(process->handle, (HMODULE)(UINT_PTR)base, m->image_name.chars, PATH_CAP);
        if (n == 0) {
            OUTPUT_DEBUG("could not determine module name");
            return m;
        }
        m->image_name.len = n < PATH_CAP ? (int)n : PATH_CAP - 1;
    }
    const wchar_t *name = path_cstr(&m->image_name);

    if (!file) {
        own_file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
        if (own_file == INVALID_HANDLE_VALUE) {
            OUTPUT_DEBUG("%ls - file not found", name);
            return m;
        }
        file = own_file;
    }
    HANDLE mapping DEFER(defer_close_handle) = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!mapping)
        return m;
    // The view keeps the mapping alive.
    BYTE *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view)
        return m;
    LARGE_INTEGER size;
    SIZE_T file_size = GetFileSizeEx(file, &size) ? (SIZE_T)size.QuadPart : 0;

    IMAGE_NT_HEADERS *nt = mgwhelp_pe_nt_headers(view, file_size);
    if (!nt) {
        OUTPUT_DEBUG("%ls - not a valid PE image", name);
        UnmapViewOfFile(view);
        return m;
    }
    m->file_base = view;
    m->file_size = file_size;
    m->nt = nt;
    m->image_base_vma = pe_image_base(nt);
    return m;
}

static void module_destroy(Module *m)
{
    if (m->dbg) {
        dwstModuleClose(m->dwarf);
        mgwhelp_dwarf_pe_finish(m->dbg);
    }
    if (m->file_base)
        UnmapViewOfFile(m->file_base);
}

// The module's DWARF, opened the first time it is needed.
static dwst_module *module_dwarf(Module *m)
{
    if (!m->dwarf_loaded) {
        m->dwarf_loaded = true;
        if (m->file_base) {
            Dwarf_Error error = NULL;
            int res = mgwhelp_dwarf_pe_init(m->file_base, m->file_size, path_cstr(&m->image_name), &m->dbg, &error);
            if (res == DW_DLV_OK)
                m->dwarf = dwstModuleOpen(m->dbg, m->image_base_vma);
            else if (res == DW_DLV_ERROR)
                dwarf_dealloc_error(NULL, error);
        }
    }
    return m->dwarf;
}

static Process *process_find(HANDLE handle)
{
    LIST_FOR(it, &processes) {
        Process *p = LIST_ENTRY(it, Process, link);
        if (p->handle == handle)
            return p;
    }
    return NULL;
}

static Module *module_lookup(Process *process, HANDLE file, const wchar_t *image_name, DWORD64 base)
{
    LIST_FOR(it, &process->modules) {
        Module *m = LIST_ENTRY(it, Module, link);
        if (m->base == base)
            return m;
    }
    return module_create(process, file, image_name, base);
}

// Forgets the module at base, if any.
static void module_remove(Process *process, DWORD64 base)
{
    LIST_FOR(it, &process->modules) {
        Module *m = LIST_ENTRY(it, Module, link);
        if (m->base == base) {
            list_remove(&m->link);
            module_destroy(m);
            pool_put(&process->module_pool, m);
            process->last_lookup.valid = false;
            return;
        }
    }
}

// Registers a module being loaded at base, retrying one that couldn't be opened before, now that
// the caller may have given its file or name.
static void module_load(HANDLE handle, HANDLE file, const wchar_t *image_name, DWORD64 base)
{
    Process *process = process_find(handle);
    if (!process)
        return;

    // An earlier lookup may have found no module here.
    process->last_lookup.valid = false;

    Module *m = module_lookup(process, file, image_name, base);
    if (m && !m->file_base) {
        module_remove(process, base);
        module_lookup(process, file, image_name, base);
    }
}

static void process_initialize(HANDLE handle)
{
    Process *p = pool_get(&process_pool);
    if (!p)
        return;
    if (arena_init(&p->arena, 64 << 20) != OK) {
        pool_put(&process_pool, p);
        return;
    }
    if (arena_init(&p->lookup_arena, 16 << 20) != OK) {
        arena_release(&p->arena);
        pool_put(&process_pool, p);
        return;
    }
    p->handle = handle;
    pool_init(&p->module_pool, &p->arena, sizeof(Module));
    list_init(&p->modules);
    array_init(&p->last_lookup.frames, &p->lookup_arena);
    list_push_front(&processes, &p->link);
}

BOOL WINAPI MgwSymInitialize(HANDLE hProcess, PCSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret = SymInitialize(hProcess, UserSearchPath, fInvadeProcess);
    if (ret)
        process_initialize(hProcess);
    return ret;
}

BOOL WINAPI MgwSymInitializeW(HANDLE hProcess, PCWSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret = SymInitializeW(hProcess, UserSearchPath, fInvadeProcess);
    if (ret)
        process_initialize(hProcess);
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
    // Forget the module, as another one may be loaded at the same address.
    Process *process = process_find(hProcess);
    if (process)
        module_remove(process, BaseOfDll);
    return SymUnloadModule64(hProcess, BaseOfDll);
}

BOOL WINAPI MgwSymUnloadModule(HANDLE hProcess, DWORD BaseOfDll)
{
    return MgwSymUnloadModule64(hProcess, BaseOfDll);
}

// The base address of the module that contains address. SymGetModuleBase64 does the same, but
// often causes problems.
static DWORD64 get_module_base(HANDLE process, DWORD64 address)
{
    if (process == GetCurrentProcess()) {
        HMODULE module = NULL;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                (LPCWSTR)(UINT_PTR)address, &module))
            return (DWORD64)(UINT_PTR)module;
    }

    // Only image mappings are modules; not heap or JIT code, for example.
    MEMORY_BASIC_INFORMATION info;
    if (VirtualQueryEx(process, (LPCVOID)(UINT_PTR)address, &info, sizeof info) != 0 && info.Type == MEM_IMAGE)
        return (DWORD64)(UINT_PTR)info.AllocationBase;

    return SymGetModuleBase64(process, address);
}

typedef struct Demangled {
    ARRAY(char) chars;
    bool full;
} Demangled;

static void demangle_put(const char *s, size_t n, void *opaque)
{
    Demangled *out = opaque;
    if (out->full || array_reserve(&out->chars, out->chars.count + (int)n + 1) != OK) {
        out->full = true;
        return;
    }
    mem_copy(out->chars.items + out->chars.count, s, n);
    out->chars.count += (int)n;
}

// mangled demangled into the arena, terminated, or NULL when it is not a mangled C++ name.
static const char *demangle(Arena *a, const char *mangled, DWORD flags)
{
    // There can be false positives, such as "_ZwTerminateProcess@8".
    if (mangled[0] != '_' || mangled[1] != 'Z')
        return NULL;

    int options = DMGL_PARAMS | DMGL_TYPES;
    if (flags & UNDNAME_NAME_ONLY)
        options = DMGL_NO_OPTS;
    if (flags & UNDNAME_NO_ARGUMENTS)
        options &= ~DMGL_PARAMS;

    Demangled out = { .full = false };
    array_init(&out.chars, a);
    if (!cplus_demangle_v3_callback(mangled, options, demangle_put, &out) || out.full
        || array_push(&out.chars, '\0') != OK)
        return NULL;
    return out.chars.items;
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
    ARENA_SCOPE(scope, &scratch);
    int len = 0;
    const char *name = to_narrow(&scratch, CP_ACP, w->Name, &len);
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

    ARENA_SCOPE(scope, &scratch);
    int len = 0;
    const wchar_t *w = to_wide(&scratch, code_page, name, &len);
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
    ARENA_SCOPE(scope, &scratch);
    ULONG max = Symbol->MaxNameLen;
    SYMBOL_INFOW *w = arena_push(&scratch, sizeof(SYMBOL_INFOW) + (size_t)max * sizeof(WCHAR), _Alignof(SYMBOL_INFOW));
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
    ARENA_SCOPE(scope, &scratch);
    ULONG max = Symbol->MaxNameLen;
    SYMBOL_INFOW *w = arena_push(&scratch, sizeof(SYMBOL_INFOW) + (size_t)max * sizeof(WCHAR), _Alignof(SYMBOL_INFOW));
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
    ARENA_SCOPE(scope, &scratch);
    int len = 0;
    wchar_t *undecorated = ARENA_NEW(&scratch, wchar_t, UndecoratedLength);
    const wchar_t *decorated = to_wide(&scratch, CP_ACP, DecoratedName, &len);
    if (!undecorated || !decorated)
        return 0;
    if (MgwUnDecorateSymbolNameW(decorated, undecorated, UndecoratedLength, Flags) == 0)
        return 0;
    const char *a = to_narrow(&scratch, CP_ACP, undecorated, &len);
    return a ? copy_truncated_a(a, len, UnDecoratedName, UndecoratedLength) : 0;
}

BOOL WINAPI MgwSymCleanup(HANDLE hProcess)
{
    Process *p = process_find(hProcess);
    if (p) {
        LIST_FOR(it, &p->modules)
            module_destroy(LIST_ENTRY(it, Module, link));
        arena_release(&p->lookup_arena);
        arena_release(&p->arena);
        list_remove(&p->link);
        pool_put(&process_pool, p);
    }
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

// The module, and the DWARF frames, of an address; valid until the next lookup.
static const Lookup *lookup_address(HANDLE handle, DWORD64 address)
{
    static const Lookup no_lookup;

    Process *p = process_find(handle);
    if (!p)
        return &no_lookup;

    Lookup *l = &p->last_lookup;
    if (l->valid && l->address == address)
        return l;

    l->valid = true;
    l->address = address;
    l->module = NULL;
    l->offset = 0;
    arena_reset(&p->lookup_arena, 0);
    array_init(&l->frames, &p->lookup_arena);

    DWORD64 base = get_module_base(handle, address);
    if (!base)
        return l;

    Module *m = module_lookup(p, NULL, NULL, base);
    if (!m || !m->file_base)
        return l;

    l->module = m;
    l->offset = m->image_base_vma + address - m->base;
    if (module_dwarf(m)
        && dwarf_find_frames(m->dwarf, path_cstr(&m->image_name), m->base, address, &l->frames) != OK)
        array_clear(&l->frames);   // part of them would number the inline frames wrong
    return l;
}

static BOOL dwarf_fill_symbol(const DwarfFrame *frame, DWORD64 mod_base, DWORD64 address, PDWORD64 displacement,
    PSYMBOL_INFOW symbol)
{
    if (!frame->function[0])
        return FALSE;

    ARENA_SCOPE(scope, &scratch);
    const char *name = frame->function;
    if (SymGetOptions() & SYMOPT_UNDNAME) {
        const char *demangled = demangle(&scratch, name, UNDNAME_NAME_ONLY);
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
    Module *m = l->module;

    // DWARF symbols first, since modules without .debug_aranges are supported.
    if (l->frames.count && dwarf_fill_symbol(&array_top(&l->frames), m->base, Address, Displacement, Symbol))
        return TRUE;

    if (m) {
        const char *found;
        int found_len;
        DWORD64 symbol_displacement = 0;
        if (pe_find_symbol(m, l->offset, &found, &found_len, &symbol_displacement)) {
            ARENA_SCOPE(scope, &scratch);
            char *name = ARENA_NEW(&scratch, char, found_len + 1);
            if (!name) {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }
            mem_copy(name, found, (size_t)found_len);
            const char *demangled = options & SYMOPT_UNDNAME ? demangle(&scratch, name, UNDNAME_NAME_ONLY) : NULL;
            symbol_set_w(Symbol, m->base, Address - symbol_displacement, MGW_SYMTAG_PUBLIC_SYMBOL, CP_ACP,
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
    ARENA_SCOPE(scope, &scratch);
    int len = 0;
    const char *decorated = to_narrow(&scratch, CP_UTF8, DecoratedName, &len);
    const char *demangled = decorated ? demangle(&scratch, decorated, Flags) : NULL;
    if (demangled) {
        // Like dbghelp, the length without the terminator.
        const wchar_t *w = to_wide(&scratch, CP_UTF8, demangled, &len);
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
        return dwarf_fill_symbol(&l->frames.items[frame_index], l->module->base, Address, Displacement, Symbol);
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
