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

// PE images for libdwarf: headers, the COFF symbol table, and DWARF from the image or from
// the debug file its .gnu_debuglink names.
#pragma once

#include <windows.h>
#include <stdbool.h>

#include <dwarf.h>
#include <libdwarf.h>

// The NT headers of a PE image mapped at base, or NULL if it is not well formed. On success the
// optional header up to the data directories, and the section headers, lie within the file.
IMAGE_NT_HEADERS *mgwhelp_pe_nt_headers(BYTE *base, SIZE_T size);

// The COFF symbol table, which MinGW linkers leave in images.
typedef struct PeSymbolTable {
    IMAGE_SYMBOL *symbols;
    DWORD count;
    const char *strings;   // NULL when the string table is missing or malformed
    DWORD strings_size;
} PeSymbolTable;

// Finds the symbol table of a validated image; false when there is none or it runs past the file.
bool mgwhelp_pe_symbol_table(BYTE *base, SIZE_T size, IMAGE_NT_HEADERS *nt, PeSymbolTable *out);

// The string at offset in the string table, or NULL when it is out of bounds.
const char *mgwhelp_pe_string(const PeSymbolTable *table, DWORD offset);

// Opens the DWARF of the image mapped at base, or of its .gnu_debuglink debug file; DW_DLV_*.
// The mapping must stay valid until mgwhelp_dwarf_pe_finish.
int mgwhelp_dwarf_pe_init(BYTE *base, SIZE_T size, const wchar_t *image, Dwarf_Debug *ret_dbg, Dwarf_Error *error);
int mgwhelp_dwarf_pe_finish(Dwarf_Debug dbg);
