/*
 * Copyright 2012 Jose Fonseca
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


#include "libdwarf_private.h"
#include "dwarf_pe.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include <string>
#include <vector>

#include "dwarf.h"
#include "libdwarf.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"  // for Dwarf_Debug_s

#include "outdbg.h"
#include "paths.h"


PIMAGE_NT_HEADERS
mgwhelp_pe_nt_headers(PBYTE lpFileBase, SIZE_T nFileSize)
{
    if (!lpFileBase || nFileSize < sizeof(IMAGE_DOS_HEADER)) {
        return NULL;
    }

    PIMAGE_DOS_HEADER pDosHeader = (PIMAGE_DOS_HEADER)lpFileBase;
    if (pDosHeader->e_magic != IMAGE_DOS_SIGNATURE || pDosHeader->e_lfanew < 0) {
        return NULL;
    }

    // Signature, file header, and optional header magic
    uint64_t ntOffset = (DWORD)pDosHeader->e_lfanew;
    if (ntOffset + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + sizeof(WORD) > nFileSize) {
        return NULL;
    }

    PIMAGE_NT_HEADERS pNtHeaders = (PIMAGE_NT_HEADERS)(lpFileBase + ntOffset);
    if (pNtHeaders->Signature != IMAGE_NT_SIGNATURE) {
        return NULL;
    }

    size_t cbOptionalHeader;
    switch (pNtHeaders->OptionalHeader.Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        cbOptionalHeader = offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory);
        break;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        cbOptionalHeader = offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
        break;
    default:
        return NULL;
    }
    if (pNtHeaders->FileHeader.SizeOfOptionalHeader < cbOptionalHeader) {
        return NULL;
    }

    uint64_t sectionsOffset = ntOffset + offsetof(IMAGE_NT_HEADERS, OptionalHeader) +
                              pNtHeaders->FileHeader.SizeOfOptionalHeader;
    uint64_t sectionsEnd = sectionsOffset + (uint64_t)pNtHeaders->FileHeader.NumberOfSections *
                                                sizeof(IMAGE_SECTION_HEADER);
    if (sectionsEnd > nFileSize) {
        return NULL;
    }

    return pNtHeaders;
}


BOOL
mgwhelp_pe_symbol_table(PBYTE lpFileBase,
                        SIZE_T nFileSize,
                        PIMAGE_NT_HEADERS pNtHeaders,
                        struct mgwhelp_pe_symbol_table *pTable)
{
    ZeroMemory(pTable, sizeof *pTable);

    DWORD PointerToSymbolTable = pNtHeaders->FileHeader.PointerToSymbolTable;
    DWORD NumberOfSymbols = pNtHeaders->FileHeader.NumberOfSymbols;
    if (PointerToSymbolTable == 0) {
        return FALSE;
    }

    uint64_t symbolsEnd =
        (uint64_t)PointerToSymbolTable + (uint64_t)NumberOfSymbols * sizeof(IMAGE_SYMBOL);
    if (symbolsEnd > nFileSize) {
        return FALSE;
    }

    pTable->pSymbols = (PIMAGE_SYMBOL)(lpFileBase + PointerToSymbolTable);
    pTable->NumberOfSymbols = NumberOfSymbols;

    // The string table follows, starting with its size, which counts the size
    // field itself.
    DWORD cbStrings;
    if (symbolsEnd + sizeof cbStrings <= nFileSize) {
        memcpy(&cbStrings, lpFileBase + symbolsEnd, sizeof cbStrings);
        if (cbStrings >= sizeof cbStrings && symbolsEnd + cbStrings <= nFileSize) {
            pTable->pStrings = (PCSTR)(lpFileBase + symbolsEnd);
            pTable->cbStrings = cbStrings;
        }
    }

    return TRUE;
}


PCSTR
mgwhelp_pe_string(const struct mgwhelp_pe_symbol_table *pTable, DWORD Offset)
{
    if (!pTable->pStrings || Offset >= pTable->cbStrings) {
        return NULL;
    }
    PCSTR pString = pTable->pStrings + Offset;
    if (!memchr(pString, 0, pTable->cbStrings - Offset)) {
        return NULL;
    }
    return pString;
}


struct pe_access_object_t {
    SIZE_T nFileSize;
    PBYTE lpFileBase;
    // Whether lpFileBase is a view of a debug file this object must unmap.
    bool bOwnView;
    PIMAGE_NT_HEADERS pNtHeaders;
    PIMAGE_SECTION_HEADER Sections;
    // Section names, with long names looked up in the string table.
    std::vector<std::string> SectionNames;
};


static int
pe_get_section_info(void *obj,
                    Dwarf_Unsigned section_index,
                    Dwarf_Obj_Access_Section_a *return_section,
                    int *error)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;

    return_section->as_addr = 0;
    if (section_index == 0) {
        /* Non-elf object formats must honor elf convention that pSection index
         * is always empty. */
        return_section->as_size = 0;
        return_section->as_name = "";
    } else {
        PIMAGE_SECTION_HEADER pSection = pe_obj->Sections + section_index - 1;
        Dwarf_Unsigned size = pSection->SizeOfRawData;
        if (pSection->Misc.VirtualSize < size) {
            size = pSection->Misc.VirtualSize;
        }
        // Don't let a truncated file send libdwarf past its end.
        if (pSection->PointerToRawData >= pe_obj->nFileSize) {
            size = 0;
        } else if (size > pe_obj->nFileSize - pSection->PointerToRawData) {
            size = pe_obj->nFileSize - pSection->PointerToRawData;
        }
        return_section->as_size = size;
        return_section->as_name = pe_obj->SectionNames[section_index - 1].c_str();
    }
    return_section->as_link = 0;
    return_section->as_info = 0;
    return_section->as_addralign = 0;
    return_section->as_entrysize = 0;

    return DW_DLV_OK;
}


static Dwarf_Small
pe_get_byte_order(void *obj)
{
    return DW_END_little;
}


static Dwarf_Small
pe_get_length_pointer_size(void *obj)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    PIMAGE_OPTIONAL_HEADER pOptionalHeader = &pe_obj->pNtHeaders->OptionalHeader;

    switch (pOptionalHeader->Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        return 4;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        return 8;
    default:
        return 0;
    }
}


static Dwarf_Unsigned
pe_get_filesize(void* obj)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    return pe_obj->nFileSize;
}


static Dwarf_Unsigned
pe_get_section_count(void *obj)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    PIMAGE_FILE_HEADER pFileHeader = &pe_obj->pNtHeaders->FileHeader;
    return pFileHeader->NumberOfSections + 1;
}


static int
pe_load_section(void *obj, Dwarf_Unsigned section_index, Dwarf_Small **return_data, int *error)
{
    pe_access_object_t *pe_obj = (pe_access_object_t *)obj;
    if (section_index == 0) {
        return DW_DLV_NO_ENTRY;
    } else {
        PIMAGE_SECTION_HEADER pSection = pe_obj->Sections + section_index - 1;
        if (pSection->PointerToRawData >= pe_obj->nFileSize) {
            return DW_DLV_NO_ENTRY;
        }
        *return_data = pe_obj->lpFileBase + pSection->PointerToRawData;
        return DW_DLV_OK;
    }
}


/*
 * Check a separate debug file against the CRC-32 its .gnu_debuglink records,
 * as binutils computes it.
 *
 * https://sourceware.org/gdb/current/onlinedocs/gdb.html/Separate-Debug-Files.html
 */
static bool
debuglink_crc_matches(const BYTE *pData, SIZE_T cbData, uint32_t expected)
{
    static uint32_t table[256];
    if (!table[1]) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? 0xedb88320U ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
    }

    uint32_t crc = 0xffffffffU;
    for (SIZE_T i = 0; i < cbData; ++i) {
        crc = table[(crc ^ pData[i]) & 0xff] ^ (crc >> 8);
    }

    return ~crc == expected;
}


/// Map a whole file for reading, or return NULL.
static PBYTE
map_file(const wchar_t *szFileName, SIZE_T *pnFileSize)
{
    HANDLE hFile = CreateFileW(szFileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, 0);
    if (hFile == INVALID_HANDLE_VALUE) {
        return NULL;
    }

    PBYTE lpFileBase = NULL;
    LARGE_INTEGER FileSize;
    if (GetFileSizeEx(hFile, &FileSize) && FileSize.QuadPart > 0 &&
        (ULONGLONG)FileSize.QuadPart <= (SIZE_T)-1) {
        HANDLE hFileMapping = CreateFileMapping(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
        if (hFileMapping) {
            // The view keeps the mapping alive.
            lpFileBase = (PBYTE)MapViewOfFile(hFileMapping, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(hFileMapping);
            *pnFileSize = (SIZE_T)FileSize.QuadPart;
        }
    }

    CloseHandle(hFile);
    return lpFileBase;
}


static const Dwarf_Obj_Access_Methods_a pe_methods = {
    pe_get_section_info,
    pe_get_byte_order,
    pe_get_length_pointer_size,
    pe_get_length_pointer_size,
    pe_get_filesize,
    pe_get_section_count,
    pe_load_section,
    NULL  // om_relocate_a_section
};


/*
 * Open the DWARF information of the image mapped at lpFileBase, unmapping it
 * when done if bOwnView.
 */
static int
pe_dwarf_init(PBYTE lpFileBase,
              SIZE_T nFileSize,
              bool bOwnView,
              const wchar_t *image,
              Dwarf_Handler errhand,
              Dwarf_Ptr errarg,
              Dwarf_Debug *ret_dbg,
              Dwarf_Error *error)
{
    int res = DW_DLV_ERROR;
    pe_access_object_t *pe_obj;
    Dwarf_Unsigned section_count;
    struct mgwhelp_pe_symbol_table SymbolTable;

    /* Initialize the internal struct */
    pe_obj = new (std::nothrow) pe_access_object_t{};
    if (!pe_obj) {
        if (bOwnView) {
            UnmapViewOfFile(lpFileBase);
        }
        return res;
    }
    pe_obj->lpFileBase = lpFileBase;
    pe_obj->nFileSize = nFileSize;
    pe_obj->bOwnView = bOwnView;

    pe_obj->pNtHeaders = mgwhelp_pe_nt_headers(pe_obj->lpFileBase, pe_obj->nFileSize);
    if (!pe_obj->pNtHeaders) {
        OutputDebug("MGWHELP: %ls - not a valid PE image\n", image);
        goto no_intfc;
    }
    pe_obj->Sections = IMAGE_FIRST_SECTION(pe_obj->pNtHeaders);

    if (!mgwhelp_pe_symbol_table(pe_obj->lpFileBase, pe_obj->nFileSize, pe_obj->pNtHeaders,
                                 &SymbolTable) &&
        pe_obj->pNtHeaders->FileHeader.PointerToSymbolTable != 0) {
        OutputDebug("MGWHELP: %ls - symbol table extends beyond image size\n", image);
        goto no_intfc;
    }

    // Section names are 8 bytes, not necessarily NUL-terminated.  Longer names,
    // which DWARF sections have, are "/<offset>" into the string table.
    for (WORD i = 0; i < pe_obj->pNtHeaders->FileHeader.NumberOfSections; ++i) {
        const char *pName = (const char *)pe_obj->Sections[i].Name;
        std::string name(pName, strnlen(pName, IMAGE_SIZEOF_SHORT_NAME));
        if (name.size() > 1 && name[0] == '/') {
            PCSTR pLongName = mgwhelp_pe_string(&SymbolTable, strtoul(&name[1], NULL, 10));
            if (pLongName) {
                name = pLongName;
            }
        }
        pe_obj->SectionNames.emplace_back(std::move(name));
    }

    // https://sourceware.org/gdb/onlinedocs/gdb/Separate-Debug-Files.html
    section_count = pe_get_section_count(pe_obj);
    for (Dwarf_Unsigned section_index = 0; section_index < section_count; ++section_index) {
        Dwarf_Obj_Access_Section_a doas;
        memset(&doas, 0, sizeof doas);
        int err = 0;
        pe_get_section_info(pe_obj, section_index, &doas, &err);
        if (!doas.as_size) {
            continue;
        }

        if (strcmp(doas.as_name, ".gnu_debuglink") == 0) {
            Dwarf_Small *data;
            if (DW_DLV_OK != pe_load_section(pe_obj, section_index, &data, &err)) {
                continue;
            }
            // debuglink is an ASCII filename from the .gnu_debuglink DWARF section,
            // padded to 4 bytes, then followed by the CRC-32 of the debug file
            size_t cbDebuglink = strnlen((const char *)data, doas.as_size);
            if (cbDebuglink == doas.as_size) {
                continue;
            }
            size_t crcOffset = (cbDebuglink + 4) & ~(size_t)3;
            bool bHaveCrc = crcOffset + sizeof(uint32_t) <= doas.as_size;
            uint32_t crc = 0;
            if (bHaveCrc) {
                memcpy(&crc, data + crcOffset, sizeof crc);
            }
            const char *debuglink = (const char *)data;
            int wlen = MultiByteToWideChar(CP_UTF8, 0, debuglink, -1, nullptr, 0);
            if (wlen <= 0) {
                continue;
            }
            std::vector<wchar_t> wbuf(wlen);
            MultiByteToWideChar(CP_UTF8, 0, debuglink, -1, wbuf.data(), wlen);
            std::wstring wDebuglink(wbuf.data());

            std::vector<std::wstring> debugSearchDirs;

            // Search on the image directory
            const wchar_t *pImageSep = getSeparatorW(image);
            std::wstring imageDir;
            if (pImageSep) {
                imageDir.append(image, pImageSep);
            }
            debugSearchDirs.emplace_back(imageDir);

            // Then search on a .debug subdirectory
            imageDir.append(L".debug\\");
            debugSearchDirs.emplace_back(imageDir);

            for (auto const &debugSearchDir : debugSearchDirs) {
                std::wstring debugImage(debugSearchDir);
                debugImage.append(wDebuglink);
                const wchar_t *debugImageStr = debugImage.c_str();
                SIZE_T nDebugFileSize = 0;
                PBYTE lpDebugFileBase = map_file(debugImageStr, &nDebugFileSize);
                if (!lpDebugFileBase) {
                    OutputDebug("MGWHELP: %ls - not found\n", debugImageStr);
                } else if (bHaveCrc &&
                           !debuglink_crc_matches(lpDebugFileBase, nDebugFileSize, crc)) {
                    OutputDebug("MGWHELP: %ls - CRC mismatch\n", debugImageStr);
                    UnmapViewOfFile(lpDebugFileBase);
                } else {
                    // Don't leak the debug file's error when falling back to the
                    // image's own DWARF below.
                    Dwarf_Error debugError = nullptr;
                    res = pe_dwarf_init(lpDebugFileBase, nDebugFileSize, true, debugImageStr,
                                        errhand, errarg, ret_dbg, &debugError);
                    if (res == DW_DLV_ERROR) {
                        dwarf_dealloc_error(nullptr, debugError);
                    }
                    break;
                }
            }

            break;
        }
    }

    if (res != DW_DLV_OK) {
        Dwarf_Obj_Access_Interface_a *intfc;

        /* Initialize the interface struct */
        intfc = (Dwarf_Obj_Access_Interface_a *)calloc(1, sizeof *intfc);
        if (!intfc) {
            goto no_intfc;
        }
        intfc->ai_object = pe_obj;
        intfc->ai_methods = &pe_methods;

        res = dwarf_object_init_b(intfc, errhand, errarg, DW_GROUPNUMBER_ANY, ret_dbg, error);
        if (res == DW_DLV_OK) {
            return res;
        }

        // Warn if no symbols found, yet this looks like a PE file generated by
        // MinGW.
        // See also http://reverseengineering.stackexchange.com/a/1826
        PIMAGE_OPTIONAL_HEADER pOptionalHeader;
        pOptionalHeader = &pe_obj->pNtHeaders->OptionalHeader;
        if (pOptionalHeader->MajorLinkerVersion == 2 && pOptionalHeader->MinorLinkerVersion >= 21) {
            OutputDebug("MGWHELP: %ls - no dwarf symbols\n", image);
        }

        free(intfc);
    }

no_intfc:
    if (pe_obj->bOwnView) {
        UnmapViewOfFile(pe_obj->lpFileBase);
    }
    delete pe_obj;
    return res;
}


int
mgwhelp_dwarf_pe_init(PBYTE lpFileBase,
                      SIZE_T nFileSize,
                      const wchar_t *image,
                      Dwarf_Handler errhand,
                      Dwarf_Ptr errarg,
                      Dwarf_Debug *ret_dbg,
                      Dwarf_Error *error)
{
    return pe_dwarf_init(lpFileBase, nFileSize, false, image, errhand, errarg, ret_dbg, error);
}


int
mgwhelp_dwarf_pe_finish(Dwarf_Debug dbg, Dwarf_Error *error)
{
    Dwarf_Obj_Access_Interface_a *intfc = dbg->de_obj_file;
    pe_access_object_t *pe_obj = (pe_access_object_t *)intfc->ai_object;

    // Finish libdwarf before freeing the object it reads from.
    int res = dwarf_object_finish(dbg);

    free(intfc);
    if (pe_obj->bOwnView) {
        UnmapViewOfFile(pe_obj->lpFileBase);
    }
    delete pe_obj;
    *error = nullptr;
    return res;
}
