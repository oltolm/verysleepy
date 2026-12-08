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


#include "libdwarf.h"
#include <assert.h>
#include <cstdlib>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <malloc.h>

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <string>
#include <vector>

#include "dwarfstack.h"
#include "outdbg.h"

#include "mgwhelp.h"

#include "dwarf_pe.h"
#include "dwarf_find.h"

#include "demangle.h"


struct mgwhelp_module {
    struct mgwhelp_module *next;

    DWORD64 Base;
    wchar_t LoadedImageName[MAX_PATH];

    // NULL if the image couldn't be opened, or isn't a valid PE image.
    PBYTE lpFileBase;
    SIZE_T nFileSize;
    PIMAGE_NT_HEADERS pNtHeaders;

    DWORD64 image_base_vma;

    // DWARF is only read on the first lookup that needs it.
    bool dwarf_loaded;
    Dwarf_Debug dbg;
    dwst_module *dwarf;
};


/*
 * The result of an address lookup.  Callers walking inline frames query the
 * same address several times in a row, so the last one is kept.
 */
struct mgwhelp_lookup {
    bool valid = false;
    DWORD64 Address = 0;
    struct mgwhelp_module *module = nullptr;
    DWORD64 Offset = 0;
    std::vector<dwarf_frame_info> frames;
};


struct mgwhelp_process {
    struct mgwhelp_process *next = nullptr;

    HANDLE hProcess = nullptr;

    struct mgwhelp_module *modules = nullptr;

    struct mgwhelp_lookup last_lookup;
};


static struct mgwhelp_process *processes = NULL;


static DWORD64 WINAPI
GetModuleBase(HANDLE hProcess, DWORD64 dwAddress);


/* We must use a memory map of the file, not read memory directly, as the
 * value of ImageBase in memory changes.
 */
static DWORD64
PEGetImageBase(PIMAGE_NT_HEADERS pNtHeaders)
{
    PIMAGE_OPTIONAL_HEADER pOptionalHeader;
    PIMAGE_OPTIONAL_HEADER32 pOptionalHeader32;
    PIMAGE_OPTIONAL_HEADER64 pOptionalHeader64;
    DWORD64 ImageBase = 0;

    pOptionalHeader = &pNtHeaders->OptionalHeader;
    pOptionalHeader32 = (PIMAGE_OPTIONAL_HEADER32)pOptionalHeader;
    pOptionalHeader64 = (PIMAGE_OPTIONAL_HEADER64)pOptionalHeader;

    switch (pOptionalHeader->Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        ImageBase = pOptionalHeader32->ImageBase;
        break;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        ImageBase = pOptionalHeader64->ImageBase;
        break;
    default:
        assert(0);
    }

    return ImageBase;
}


/*
 * Search for the symbol on PE's symbol table.
 *
 * Symbols for which there's no DWARF debugging information might still appear there, put by MinGW
 * linker.
 *
 * - https://msdn.microsoft.com/en-gb/library/ms809762.aspx
 *   - https://www.microsoft.com/msj/backissues86.aspx
 * - http://go.microsoft.com/fwlink/p/?linkid=84140
 */
static BOOL
pe_find_symbol(struct mgwhelp_module *module,
               DWORD64 Addr,
               std::string &SymbolName,
               PDWORD64 pDisplacement)
{
    PIMAGE_NT_HEADERS pNtHeaders = module->pNtHeaders;
    PIMAGE_OPTIONAL_HEADER pOptionalHeader;
    PIMAGE_OPTIONAL_HEADER32 pOptionalHeader32;
    PIMAGE_OPTIONAL_HEADER64 pOptionalHeader64;
    DWORD64 ImageBase = 0;
    BOOL bUnderscore = TRUE;

    struct mgwhelp_pe_symbol_table SymbolTable;
    if (!mgwhelp_pe_symbol_table(module->lpFileBase, module->nFileSize, pNtHeaders,
                                 &SymbolTable)) {
        if (pNtHeaders->FileHeader.PointerToSymbolTable != 0) {
            OutputDebug("MGWHELP: %ls - symbol table extends beyond image size\n",
                        module->LoadedImageName);
        }
        return FALSE;
    }

    PIMAGE_SECTION_HEADER Sections = IMAGE_FIRST_SECTION(pNtHeaders);
    WORD NumberOfSections = pNtHeaders->FileHeader.NumberOfSections;
    pOptionalHeader = &pNtHeaders->OptionalHeader;
    pOptionalHeader32 = (PIMAGE_OPTIONAL_HEADER32)pOptionalHeader;
    pOptionalHeader64 = (PIMAGE_OPTIONAL_HEADER64)pOptionalHeader;

    switch (pOptionalHeader->Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        ImageBase = pOptionalHeader32->ImageBase;
        break;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        ImageBase = pOptionalHeader64->ImageBase;
        bUnderscore = FALSE;
        break;
    default:
        assert(0);
        return FALSE;
    }

    DWORD64 Displacement = ~(DWORD64)0;
    BOOL bRet = FALSE;

    DWORD i;
    for (i = 0; i < SymbolTable.NumberOfSymbols; ++i) {
        PIMAGE_SYMBOL pSymbol = &SymbolTable.pSymbols[i];

        if (ISFCN(pSymbol->Type)) {
            DWORD64 SymbolAddr = pSymbol->Value;
            SHORT SectionNumber = pSymbol->SectionNumber;
            if (SectionNumber > NumberOfSections) {
                goto next;
            }
            if (SectionNumber > 0) {
                PIMAGE_SECTION_HEADER pSection = Sections + SectionNumber - 1;
                SymbolAddr += ImageBase + pSection->VirtualAddress;
            }

            LPCSTR pName;
            char ShortName[9];
            if (pSymbol->N.Name.Short != 0) {
                strncpy(ShortName, (LPCSTR)pSymbol->N.ShortName, 8);
                ShortName[8] = '\0';
                pName = ShortName;
            } else {
                pName = mgwhelp_pe_string(&SymbolTable, pSymbol->N.Name.Long);
                if (!pName) {
                    goto next;
                }
            }

            if (bUnderscore && pName[0] == '_') {
                pName = &pName[1];
            }

            if (0) {
                OutputDebug("%04lu: 0x%08I64X %s\n", i, SymbolAddr, pName);
            }

            if (SymbolAddr <= Addr && pName[0] != '.') {
                DWORD64 SymbolDisp = Addr - SymbolAddr;
                if (SymbolDisp < Displacement) {
                    SymbolName = pName;

                    bRet = TRUE;

                    Displacement = SymbolDisp;

                    if (Displacement == 0) {
                        break;
                    }
                }
            }
        }

    next:
        i += pSymbol->NumberOfAuxSymbols;
    }

    if (pDisplacement) {
        *pDisplacement = Displacement;
    }

    return bRet;
}


/// Copy s to dst, cut short to fit cch characters with the terminator.
/// Returns the number of characters copied, without the terminator.
template <class Char>
static ULONG
copyTruncated(const std::basic_string<Char> &s, Char *dst, size_t cch)
{
    if (cch == 0) {
        return 0;
    }
    size_t n = std::min(s.size(), cch - 1);
    // Don't split a UTF-16 surrogate pair.
    if (sizeof(Char) == sizeof(WCHAR) && n > 0 && n < s.size() && s[n - 1] >= 0xd800 &&
        s[n - 1] <= 0xdbff) {
        --n;
    }
    memcpy(dst, s.data(), n * sizeof(Char));
    dst[n] = 0;
    return (ULONG)n;
}


static std::wstring
toWide(UINT CodePage, const char *s)
{
    int n = MultiByteToWideChar(CodePage, 0, s, -1, nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CodePage, 0, s, -1, &w[0], n);
    w.resize(n - 1);
    return w;
}


static std::string
toNarrow(UINT CodePage, const wchar_t *s)
{
    int n = WideCharToMultiByte(CodePage, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return {};
    }
    std::string a(n, '\0');
    WideCharToMultiByte(CodePage, 0, s, -1, &a[0], n, nullptr, nullptr);
    a.resize(n - 1);
    return a;
}


static struct mgwhelp_module *
mgwhelp_module_create(struct mgwhelp_process *process, HANDLE hFile, PCWSTR ImageName, DWORD64 Base)
{
    struct mgwhelp_module *module;
    BOOL bOwnFile;
    DWORD dwFileSizeHi;
    DWORD dwFileSizeLo;
    HANDLE hFileMapping;

    module = (struct mgwhelp_module *)calloc(1, sizeof *module);
    if (!module) {
        goto no_module;
    }

    module->Base = Base;

    if (ImageName) {
        wcsncpy(module->LoadedImageName, ImageName, _countof(module->LoadedImageName));
        module->LoadedImageName[MAX_PATH - 1] = L'\0';
    } else {
        /* SymGetModuleInfo64 is not reliable for this, as explained in
         * https://msdn.microsoft.com/en-us/library/windows/desktop/ms681336.aspx
         */
        DWORD dwRet;
        dwRet = GetModuleFileNameExW(process->hProcess, (HMODULE)(UINT_PTR)Base,
                                     module->LoadedImageName, _countof(module->LoadedImageName));
        if (dwRet == 0) {
            OutputDebug("MGWHELP: could not determine module name\n");
            goto no_module_name;
        }
    }

    bOwnFile = FALSE;
    if (!hFile) {
        hFile = CreateFileW(module->LoadedImageName, GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
        if (hFile == INVALID_HANDLE_VALUE) {
            OutputDebug("MGWHELP: %ls - file not found\n", module->LoadedImageName);
            goto no_module_name;
        }
        bOwnFile = TRUE;
    }

    hFileMapping = CreateFileMapping(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hFileMapping) {
        goto no_file_mapping;
    }

    // The view keeps the mapping alive.
    module->lpFileBase = (PBYTE)MapViewOfFile(hFileMapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(hFileMapping);
    if (!module->lpFileBase) {
        goto no_file_mapping;
    }

    dwFileSizeHi = 0;
    dwFileSizeLo = GetFileSize(hFile, &dwFileSizeHi);
    module->nFileSize = dwFileSizeLo;
#ifdef _WIN64
    module->nFileSize |= (SIZE_T)dwFileSizeHi << 32;
#else
    assert(dwFileSizeHi == 0);
#endif

    module->pNtHeaders = mgwhelp_pe_nt_headers(module->lpFileBase, module->nFileSize);
    if (!module->pNtHeaders) {
        OutputDebug("MGWHELP: %ls - not a valid PE image\n", module->LoadedImageName);
        UnmapViewOfFile(module->lpFileBase);
        module->lpFileBase = NULL;
        goto no_file_mapping;
    }

    module->image_base_vma = PEGetImageBase(module->pNtHeaders);

    if (bOwnFile) {
        CloseHandle(hFile);
    }

    module->next = process->modules;
    process->modules = module;

    return module;

no_file_mapping:
    if (bOwnFile) {
        CloseHandle(hFile);
    }
no_module_name:
    // Remember the module without symbols, so that lookups don't retry
    // opening it every time.
    module->next = process->modules;
    process->modules = module;
    return module;
no_module:
    return NULL;
}


static void
mgwhelp_module_destroy(struct mgwhelp_module *module)
{
    if (module->dbg) {
        Dwarf_Error error = 0;
        dwstModuleClose(module->dwarf);
        mgwhelp_dwarf_pe_finish(module->dbg, &error);
    }

    if (module->lpFileBase) {
        UnmapViewOfFile(module->lpFileBase);
    }
    free(module);
}


/// Open the module's DWARF information, the first time it's needed.
static dwst_module *
mgwhelp_module_dwarf(struct mgwhelp_module *module)
{
    if (!module->dwarf_loaded) {
        module->dwarf_loaded = true;
        if (module->lpFileBase) {
            Dwarf_Error error = nullptr;
            int res = mgwhelp_dwarf_pe_init(module->lpFileBase, module->nFileSize,
                                            module->LoadedImageName, 0, 0, &module->dbg, &error);
            if (res == DW_DLV_OK) {
                module->dwarf = dwstModuleOpen(module->dbg, module->image_base_vma);
            } else if (res == DW_DLV_ERROR) {
                dwarf_dealloc_error(nullptr, error);
            }
        }
    }
    return module->dwarf;
}


static struct mgwhelp_process *
mgwhelp_process_lookup(HANDLE hProcess);

static struct mgwhelp_module *
mgwhelp_module_lookup(HANDLE hProcess, HANDLE hFile, PCWSTR ImageName, DWORD64 Base)
{
    struct mgwhelp_process *process;
    struct mgwhelp_module *module;

    process = mgwhelp_process_lookup(hProcess);
    if (!process) {
        return NULL;
    }

    module = process->modules;
    while (module) {
        if (module->Base == Base)
            return module;

        module = module->next;
    }

    return mgwhelp_module_create(process, hFile, ImageName, Base);
}


/// Forget the module at Base, if any.
static void
mgwhelp_module_remove(struct mgwhelp_process *process, DWORD64 Base)
{
    struct mgwhelp_module **link = &process->modules;
    while (*link) {
        struct mgwhelp_module *module = *link;
        if (module->Base == Base) {
            *link = module->next;
            mgwhelp_module_destroy(module);
            process->last_lookup.valid = false;
            return;
        }
        link = &module->next;
    }
}


/*
 * Register a module being loaded at Base, retrying one that couldn't be opened
 * before, now that the caller may have given its file or name.
 */
static void
mgwhelp_module_load(HANDLE hProcess, HANDLE hFile, PCWSTR ImageName, DWORD64 Base)
{
    struct mgwhelp_process *process = mgwhelp_process_lookup(hProcess);
    if (!process) {
        return;
    }

    // An earlier lookup may have found no module here.
    process->last_lookup.valid = false;

    struct mgwhelp_module *module = mgwhelp_module_lookup(hProcess, hFile, ImageName, Base);
    if (module && !module->lpFileBase) {
        mgwhelp_module_remove(process, Base);
        mgwhelp_module_lookup(hProcess, hFile, ImageName, Base);
    }
}


static struct mgwhelp_process *
mgwhelp_process_lookup(HANDLE hProcess)
{
    struct mgwhelp_process *process;

    process = processes;
    while (process) {
        if (process->hProcess == hProcess)
            return process;

        process = process->next;
    }

    return NULL;
}




static void
mgwhelp_initialize(HANDLE hProcess)
{
    struct mgwhelp_process *process;

    process = new (std::nothrow) mgwhelp_process;
    if (process) {
        process->hProcess = hProcess;

        process->next = processes;
        processes = process;
    }
}


BOOL WINAPI
MgwSymInitialize(HANDLE hProcess, PCSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret;

    ret = SymInitialize(hProcess, UserSearchPath, fInvadeProcess);

    if (ret) {
        mgwhelp_initialize(hProcess);
    }

    return ret;
}


BOOL WINAPI
MgwSymInitializeW(HANDLE hProcess, PCWSTR UserSearchPath, BOOL fInvadeProcess)
{
    BOOL ret;

    ret = SymInitializeW(hProcess, UserSearchPath, fInvadeProcess);

    if (ret) {
        mgwhelp_initialize(hProcess);
    }

    return ret;
}


DWORD WINAPI
MgwSymSetOptions(DWORD SymOptions)
{
    return SymSetOptions(SymOptions);
}


DWORD64 WINAPI
MgwSymLoadModuleEx(HANDLE hProcess,
                   HANDLE hFile,
                   PCSTR ImageName,
                   PCSTR ModuleName,
                   DWORD64 BaseOfDll,
                   DWORD DllSize,
                   PMODLOAD_DATA Data,
                   DWORD Flags)
{
    DWORD64 dwRet =
        SymLoadModuleEx(hProcess, hFile, ImageName, ModuleName, BaseOfDll, DllSize, Data, Flags);
    // Callers check GetLastError() when dwRet is 0.
    DWORD dwLastError = GetLastError();

    if (BaseOfDll) {
        wchar_t ImageNameBuf[MAX_PATH];
        PCWSTR ImageNameW = nullptr;
        if (ImageName) {
            MultiByteToWideChar(CP_ACP, 0, ImageName, -1, ImageNameBuf, _countof(ImageNameBuf));
            ImageNameW = ImageNameBuf;
        }
        mgwhelp_module_load(hProcess, hFile, ImageNameW, BaseOfDll);
    }

    SetLastError(dwLastError);
    return dwRet;
}


DWORD64 WINAPI
MgwSymLoadModuleExW(HANDLE hProcess,
                    HANDLE hFile,
                    PCWSTR ImageName,
                    PCWSTR ModuleName,
                    DWORD64 BaseOfDll,
                    DWORD DllSize,
                    PMODLOAD_DATA Data,
                    DWORD Flags)
{
    DWORD64 dwRet =
        SymLoadModuleExW(hProcess, hFile, ImageName, ModuleName, BaseOfDll, DllSize, Data, Flags);
    // Callers check GetLastError() when dwRet is 0.
    DWORD dwLastError = GetLastError();

    if (BaseOfDll) {
        mgwhelp_module_load(hProcess, hFile, ImageName, BaseOfDll);
    }

    SetLastError(dwLastError);
    return dwRet;
}


BOOL WINAPI
MgwSymUnloadModule64(HANDLE hProcess, DWORD64 BaseOfDll)
{
    // Forget the module, as another one may be loaded at the same address.
    struct mgwhelp_process *process = mgwhelp_process_lookup(hProcess);
    if (process) {
        mgwhelp_module_remove(process, BaseOfDll);
    }

    return SymUnloadModule64(hProcess, BaseOfDll);
}


BOOL WINAPI
MgwSymUnloadModule(HANDLE hProcess, DWORD BaseOfDll)
{
    return MgwSymUnloadModule64(hProcess, BaseOfDll);
}


/*
 * The GetModuleBase function retrieves the base address of the module that
 * contains the specified address.
 *
 * Same as SymGetModuleBase64, but that seems to often cause problems.
 */
static DWORD64 WINAPI
GetModuleBase(HANDLE hProcess, DWORD64 dwAddress)
{
    if (hProcess == GetCurrentProcess()) {
        HMODULE hModule = NULL;
        BOOL bRet = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       (LPCWSTR)(UINT_PTR)dwAddress, &hModule);
        if (bRet) {
            return (DWORD64)(UINT_PTR)hModule;
        }
    }

    // Only image mappings are modules; not heap or JIT code, for example.
    MEMORY_BASIC_INFORMATION Buffer;
    if (VirtualQueryEx(hProcess, (LPCVOID)(UINT_PTR)dwAddress, &Buffer, sizeof Buffer) != 0 &&
        Buffer.Type == MEM_IMAGE) {
        return (DWORD64)(UINT_PTR)Buffer.AllocationBase;
    }

    return SymGetModuleBase64(hProcess, dwAddress);
}


static char *
demangle(const char *mangled, DWORD Flags)
{
    assert(mangled);

    // There can be false positives, such as "_ZwTerminateProcess@8"
    if (mangled[0] != '_' || mangled[1] != 'Z') {
        return NULL;
    }

    int options = DMGL_PARAMS | DMGL_TYPES;
    if (Flags & UNDNAME_NAME_ONLY) {
        options = DMGL_NO_OPTS;
    }
    if (Flags & UNDNAME_NO_ARGUMENTS) {
        options &= ~DMGL_PARAMS;
    }

    return cplus_demangle_v3(mangled, options);
}


static void
SymbolWToA(PSYMBOL_INFOW SymbolW, PSYMBOL_INFO Symbol)
{
    // Everything but the name, which is converted.
    Symbol->TypeIndex = SymbolW->TypeIndex;
    Symbol->info = SymbolW->info; // "Index" in the Windows SDK
    Symbol->Size = SymbolW->Size;
    Symbol->ModBase = SymbolW->ModBase;
    Symbol->Flags = SymbolW->Flags;
    Symbol->Value = SymbolW->Value;
    Symbol->Address = SymbolW->Address;
    Symbol->Register = SymbolW->Register;
    Symbol->Scope = SymbolW->Scope;
    Symbol->Tag = SymbolW->Tag;

    // NameLen, as dbghelp's, does not count the terminator. A name too
    // long for the buffer is cut short, and still terminated.
    Symbol->NameLen =
        copyTruncated(toNarrow(CP_ACP, SymbolW->Name), Symbol->Name, Symbol->MaxNameLen);
}


// From cvconst.h's SymTagEnum, which mingw-w64 doesn't provide.
#define MGW_SYMTAG_FUNCTION 5
#define MGW_SYMTAG_PUBLIC_SYMBOL 10


/// Fill in a symbol mgwhelp resolved itself, with its name in CodePage, and
/// NameLen without the terminator, as dbghelp does.
static void
SymbolSetW(PSYMBOL_INFOW Symbol,
           DWORD64 ModBase,
           DWORD64 Address,
           ULONG Tag,
           UINT CodePage,
           const char *name)
{
    Symbol->TypeIndex = 0;
    Symbol->Reserved[0] = 0;
    Symbol->Reserved[1] = 0;
    Symbol->info = 0; // "Index" in the Windows SDK
    Symbol->Size = 0;
    Symbol->ModBase = ModBase;
    Symbol->Flags = 0;
    Symbol->Value = 0;
    Symbol->Address = Address;
    Symbol->Register = 0;
    Symbol->Scope = 0;
    Symbol->Tag = Tag;
    Symbol->NameLen = copyTruncated(toWide(CodePage, name), Symbol->Name, Symbol->MaxNameLen);
}


/*
 * Call the wide variant of a symbol function, into a zeroed buffer with room
 * for as many characters as the caller's, and convert the result.  The other
 * fields, e.g. Flags, which lets callers detect symbols that were merely
 * derived from DLL exports, are propagated too.
 */
template <class Func>
static BOOL
SymbolCallA(PSYMBOL_INFO Symbol, Func func)
{
    ULONG MaxNameLen = Symbol->MaxNameLen;
    std::vector<BYTE> buffer(sizeof(SYMBOL_INFOW) + (size_t)MaxNameLen * sizeof(WCHAR));
    PSYMBOL_INFOW SymbolW = (PSYMBOL_INFOW)buffer.data();
    SymbolW->SizeOfStruct = sizeof *SymbolW;
    SymbolW->MaxNameLen = MaxNameLen;
    if (!func(SymbolW)) {
        return FALSE;
    }
    SymbolWToA(SymbolW, Symbol);
    return TRUE;
}


static void
LineWToA(PIMAGEHLP_LINEW64 LineW, PIMAGEHLP_LINE64 Line)
{
    // https://msdn.microsoft.com/en-us/library/windows/desktop/ms681330.aspx
    // states that SymGetLineFromAddrW64 "returns a pointer to a buffer
    // that may be reused by another function" and that callers should be
    // "sure to copy the data returned to another buffer immediately",
    // therefore the static buffer should be safe.
    static std::string FileName;
    FileName = toNarrow(CP_ACP, LineW->FileName);
    Line->Key = LineW->Key;
    Line->FileName = &FileName[0];
    Line->LineNumber = LineW->LineNumber;
    Line->Address = LineW->Address;
}


BOOL WINAPI
MgwSymFromAddr(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFO Symbol)
{
    return SymbolCallA(Symbol, [&](PSYMBOL_INFOW SymbolW) {
        return MgwSymFromAddrW(hProcess, Address, Displacement, SymbolW);
    });
}


BOOL WINAPI
MgwSymGetLineFromAddr64(HANDLE hProcess,
                        DWORD64 dwAddr,
                        PDWORD pdwDisplacement,
                        PIMAGEHLP_LINE64 Line)
{
    IMAGEHLP_LINEW64 LineW;
    ZeroMemory(&LineW, sizeof LineW);
    LineW.SizeOfStruct = sizeof LineW;
    if (MgwSymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, &LineW)) {
        LineWToA(&LineW, Line);
        return TRUE;
    } else {
        return FALSE;
    }
}


BOOL WINAPI
MgwSymFromInlineContext(HANDLE hProcess,
                        DWORD64 Address,
                        ULONG InlineContext,
                        PDWORD64 Displacement,
                        PSYMBOL_INFO Symbol)
{
    return SymbolCallA(Symbol, [&](PSYMBOL_INFOW SymbolW) {
        return MgwSymFromInlineContextW(hProcess, Address, InlineContext, Displacement, SymbolW);
    });
}


BOOL WINAPI
MgwSymGetLineFromInlineContext(HANDLE hProcess,
                               DWORD64 dwAddr,
                               ULONG InlineContext,
                               DWORD64 qwModuleBaseAddress,
                               PDWORD pdwDisplacement,
                               PIMAGEHLP_LINE64 Line)
{
    IMAGEHLP_LINEW64 LineW;
    ZeroMemory(&LineW, sizeof LineW);
    LineW.SizeOfStruct = sizeof LineW;
    if (MgwSymGetLineFromInlineContextW(hProcess, dwAddr, InlineContext, qwModuleBaseAddress,
                                        pdwDisplacement, &LineW)) {
        LineWToA(&LineW, Line);
        return TRUE;
    } else {
        return FALSE;
    }
}


DWORD WINAPI
MgwUnDecorateSymbolName(PCSTR DecoratedName,
                        PSTR UnDecoratedName,
                        DWORD UndecoratedLength,
                        DWORD Flags)
{
    if (UndecoratedLength == 0) {
        return 0;
    }

    // No character takes less than a byte, so whatever fits the caller's
    // buffer fits in as many UTF-16 characters.
    std::vector<wchar_t> UnDecoratedNameW(UndecoratedLength);
    DWORD len = MgwUnDecorateSymbolNameW(toWide(CP_ACP, DecoratedName).c_str(),
                                         UnDecoratedNameW.data(), UndecoratedLength, Flags);
    if (len == 0) {
        return 0;
    }
    return copyTruncated(toNarrow(CP_ACP, UnDecoratedNameW.data()), UnDecoratedName,
                         UndecoratedLength);
}


BOOL WINAPI
MgwSymCleanup(HANDLE hProcess)
{
    struct mgwhelp_process **link;
    struct mgwhelp_process *process;
    struct mgwhelp_module *module;

    link = &processes;
    process = *link;
    while (process) {
        if (process->hProcess == hProcess) {
            module = process->modules;
            while (module) {
                struct mgwhelp_module *next = module->next;

                mgwhelp_module_destroy(module);

                module = next;
            }

            *link = process->next;
            delete process;
            break;
        }

        link = &process->next;
        process = *link;
    }

    return SymCleanup(hProcess);
}


// Unicode stubs


/*
 * Inline frame contexts.
 *
 * The Windows SDK lays them out as { BYTE FrameId; BYTE FrameType; WORD
 * FrameSignature; }, but mingw-w64's dbghelp.h doesn't define that.  For DWARF
 * modules the frame id is the index into dwarf_find_frames(), so callers can
 * increment the context to walk out from the innermost inlined function.
 */
#define MGW_STACK_FRAME_TYPE_INLINE 0x02

static inline bool
isInlineContext(ULONG InlineContext)
{
    return ((InlineContext >> 8) & 0xff) == MGW_STACK_FRAME_TYPE_INLINE;
}

static inline DWORD
inlineContextFrameIndex(ULONG InlineContext)
{
    return InlineContext & 0xff;
}

static inline ULONG
makeInlineContext(DWORD FrameIndex)
{
    return (MGW_STACK_FRAME_TYPE_INLINE << 8) | FrameIndex;
}


/*
 * Look up the module, and the DWARF frames, of an address.  The result is only
 * valid until the next lookup.
 */
static const struct mgwhelp_lookup &
mgwhelp_lookup_address(HANDLE hProcess, DWORD64 Address)
{
    static const struct mgwhelp_lookup no_lookup;

    struct mgwhelp_process *process = mgwhelp_process_lookup(hProcess);
    if (!process) {
        return no_lookup;
    }

    struct mgwhelp_lookup &lookup = process->last_lookup;
    if (lookup.valid && lookup.Address == Address) {
        return lookup;
    }

    lookup.valid = true;
    lookup.Address = Address;
    lookup.module = nullptr;
    lookup.Offset = 0;
    lookup.frames.clear();

    DWORD64 Base = GetModuleBase(hProcess, Address);
    if (!Base) {
        return lookup;
    }

    struct mgwhelp_module *module = mgwhelp_module_lookup(hProcess, 0, NULL, Base);
    if (!module || !module->lpFileBase) {
        return lookup;
    }

    lookup.module = module;
    lookup.Offset = module->image_base_vma + Address - module->Base;
    if (mgwhelp_module_dwarf(module)) {
        lookup.frames =
            dwarf_find_frames(module->dwarf, module->LoadedImageName, module->Base, Address);
    }
    return lookup;
}


static BOOL
dwarf_fill_symbol(const dwarf_frame_info &frame,
                  DWORD64 ModBase,
                  DWORD64 Address,
                  PDWORD64 Displacement,
                  PSYMBOL_INFOW Symbol)
{
    if (frame.functionname.empty()) {
        return FALSE;
    }

    const char *name = frame.functionname.c_str();
    if (SymGetOptions() & SYMOPT_UNDNAME) {
        char *output_buffer = demangle(name, UNDNAME_NAME_ONLY);
        if (output_buffer) {
            name = output_buffer;
        }
    }
    SymbolSetW(Symbol, ModBase, Address - frame.offset_addr, MGW_SYMTAG_FUNCTION, CP_UTF8, name);
    if (name != frame.functionname.c_str()) {
        free((void *)name);
    }
    if (Displacement) {
        *Displacement = frame.offset_addr;
    }
    return TRUE;
}


static BOOL
dwarf_fill_line(const dwarf_frame_info &frame,
                DWORD64 Address,
                PDWORD pdwDisplacement,
                PIMAGEHLP_LINEW64 Line)
{
    if (frame.filename.empty()) {
        return FALSE;
    }

    // See LineWToA() on why a static buffer is fine.
    static std::wstring FileName;
    FileName = frame.filename;
    Line->Key = nullptr;
    Line->FileName = &FileName[0];
    Line->LineNumber = frame.line;
    Line->Address = Address - frame.line_offset_addr;

    if (pdwDisplacement) {
        *pdwDisplacement = (DWORD)frame.line_offset_addr;
    }
    return TRUE;
}


BOOL WINAPI
MgwSymFromAddrW(HANDLE hProcess, DWORD64 Address, PDWORD64 Displacement, PSYMBOL_INFOW Symbol)
{
    DWORD dwOptions = SymGetOptions();

    const struct mgwhelp_lookup &lookup = mgwhelp_lookup_address(hProcess, Address);
    mgwhelp_module *module = lookup.module;

    // search DWARF symbols first, since we support modules without .debug_aranges
    if (!lookup.frames.empty() &&
        dwarf_fill_symbol(lookup.frames.back(), module->Base, Address, Displacement, Symbol)) {
        return TRUE;
    }

    if (module) {
        std::string symbol_name;
        DWORD64 SymbolDisplacement = 0;
        if (pe_find_symbol(module, lookup.Offset, symbol_name, &SymbolDisplacement)) {
            const char *name = symbol_name.c_str();
            char *output_buffer = NULL;
            if (dwOptions & SYMOPT_UNDNAME) {
                output_buffer = demangle(name, UNDNAME_NAME_ONLY);
                if (output_buffer) {
                    name = output_buffer;
                }
            }
            SymbolSetW(Symbol, module->Base, Address - SymbolDisplacement,
                       MGW_SYMTAG_PUBLIC_SYMBOL, CP_ACP, name);
            free(output_buffer);
            if (Displacement) {
                *Displacement = SymbolDisplacement;
            }
            return TRUE;
        }
    }

    return SymFromAddrW(hProcess, Address, Displacement, Symbol);
}


BOOL WINAPI
MgwSymGetLineFromAddrW64(HANDLE hProcess,
                         DWORD64 dwAddr,
                         PDWORD pdwDisplacement,
                         PIMAGEHLP_LINEW64 Line)
{
    const std::vector<dwarf_frame_info> &frames = mgwhelp_lookup_address(hProcess, dwAddr).frames;
    if (!frames.empty() && dwarf_fill_line(frames.back(), dwAddr, pdwDisplacement, Line)) {
        return TRUE;
    }

    return SymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, Line);
}

EXTERN_C DWORD WINAPI
MgwUnDecorateSymbolNameW(PCWSTR DecoratedName,
                         PWSTR UnDecoratedName,
                         DWORD UndecoratedLength,
                         DWORD Flags)
{
    assert(DecoratedName != NULL);

    std::string DecoratedNameA = toNarrow(CP_UTF8, DecoratedName);

    char *output_buffer = demangle(DecoratedNameA.c_str(), Flags);
    if (output_buffer) {
        // Like dbghelp, return the length without the terminator.
        DWORD len =
            copyTruncated(toWide(CP_UTF8, output_buffer), UnDecoratedName, UndecoratedLength);
        free(output_buffer);
        return len;
    }

    return UnDecorateSymbolNameW(DecoratedName, UnDecoratedName, UndecoratedLength, Flags);
}


DWORD WINAPI
MgwSymAddrIncludeInlineTrace(HANDLE hProcess, DWORD64 Address)
{
    const std::vector<dwarf_frame_info> &frames = mgwhelp_lookup_address(hProcess, Address).frames;
    if (!frames.empty()) {
        return frames.size() - 1;
    }

    return SymAddrIncludeInlineTrace(hProcess, Address);
}


BOOL WINAPI
MgwSymQueryInlineTrace(HANDLE hProcess,
                       DWORD64 StartAddress,
                       DWORD StartContext,
                       DWORD64 StartRetAddress,
                       DWORD64 CurAddress,
                       LPDWORD CurContext,
                       LPDWORD CurFrameIndex)
{
    const std::vector<dwarf_frame_info> &frames =
        mgwhelp_lookup_address(hProcess, CurAddress).frames;
    if (!frames.empty()) {
        DWORD InlineCount = frames.size() - 1;
        if (InlineCount == 0) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        // Keep the start context's frame when it refers to the same address.
        DWORD FrameIndex = 0;
        if (CurAddress == StartAddress && isInlineContext(StartContext) &&
            inlineContextFrameIndex(StartContext) < InlineCount) {
            FrameIndex = inlineContextFrameIndex(StartContext);
        }

        *CurContext = makeInlineContext(FrameIndex);
        *CurFrameIndex = FrameIndex;
        return TRUE;
    }

    return SymQueryInlineTrace(hProcess, StartAddress, StartContext, StartRetAddress, CurAddress,
                               CurContext, CurFrameIndex);
}


BOOL WINAPI
MgwSymFromInlineContextW(HANDLE hProcess,
                         DWORD64 Address,
                         ULONG InlineContext,
                         PDWORD64 Displacement,
                         PSYMBOL_INFOW Symbol)
{
    if (!isInlineContext(InlineContext)) {
        return MgwSymFromAddrW(hProcess, Address, Displacement, Symbol);
    }

    const struct mgwhelp_lookup &lookup = mgwhelp_lookup_address(hProcess, Address);
    const std::vector<dwarf_frame_info> &frames = lookup.frames;
    if (!frames.empty()) {
        DWORD FrameIndex = inlineContextFrameIndex(InlineContext);
        if (FrameIndex >= frames.size() - 1) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return dwarf_fill_symbol(frames[FrameIndex], lookup.module->Base, Address, Displacement,
                                 Symbol);
    }

    return SymFromInlineContextW(hProcess, Address, InlineContext, Displacement, Symbol);
}


BOOL WINAPI
MgwSymGetLineFromInlineContextW(HANDLE hProcess,
                                DWORD64 dwAddr,
                                ULONG InlineContext,
                                DWORD64 qwModuleBaseAddress,
                                PDWORD pdwDisplacement,
                                PIMAGEHLP_LINEW64 Line)
{
    if (!isInlineContext(InlineContext)) {
        return MgwSymGetLineFromAddrW64(hProcess, dwAddr, pdwDisplacement, Line);
    }

    const std::vector<dwarf_frame_info> &frames = mgwhelp_lookup_address(hProcess, dwAddr).frames;
    if (!frames.empty()) {
        DWORD FrameIndex = inlineContextFrameIndex(InlineContext);
        if (FrameIndex >= frames.size() - 1) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return dwarf_fill_line(frames[FrameIndex], dwAddr, pdwDisplacement, Line);
    }

    return SymGetLineFromInlineContextW(hProcess, dwAddr, InlineContext, qwModuleBaseAddress,
                                        pdwDisplacement, Line);
}
