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


#pragma once

#include <windows.h>

#include <dwarf.h>
#include <libdwarf.h>


#ifdef __cplusplus
extern "C" {
#endif


/*
 * Validate the headers of a PE image mapped at lpFileBase, nFileSize bytes
 * long, and return its NT headers, or NULL if it's not a well-formed PE file.
 * On success the optional header fields up to the data directories, and the
 * section headers, are known to lie within the file.
 */
PIMAGE_NT_HEADERS
mgwhelp_pe_nt_headers(PBYTE lpFileBase, SIZE_T nFileSize);


/*
 * COFF symbol table, which MinGW linkers leave in images.
 */
struct mgwhelp_pe_symbol_table {
    PIMAGE_SYMBOL pSymbols;
    DWORD NumberOfSymbols;

    // NULL if the string table is missing or malformed.
    PCSTR pStrings;
    DWORD cbStrings;
};

/*
 * Locate the COFF symbol table of a validated image.  Returns FALSE if there's
 * none, or it extends beyond the file.
 */
BOOL
mgwhelp_pe_symbol_table(PBYTE lpFileBase,
                        SIZE_T nFileSize,
                        PIMAGE_NT_HEADERS pNtHeaders,
                        struct mgwhelp_pe_symbol_table *pTable);

/*
 * Return the string at Offset in the string table, or NULL if Offset or the
 * string are out of bounds.
 */
PCSTR
mgwhelp_pe_string(const struct mgwhelp_pe_symbol_table *pTable, DWORD Offset);


/*
 * Open the DWARF information of the PE image mapped at lpFileBase, or of the
 * separate debug file its .gnu_debuglink section names.  The mapping must stay
 * valid until mgwhelp_dwarf_pe_finish().
 */
int
mgwhelp_dwarf_pe_init(PBYTE lpFileBase,
                      SIZE_T nFileSize,
                      const wchar_t *image,
                      Dwarf_Handler errhand,
                      Dwarf_Ptr errarg,
                      Dwarf_Debug *ret_dbg,
                      Dwarf_Error *error);

int
mgwhelp_dwarf_pe_finish(Dwarf_Debug dbg, Dwarf_Error *error);


#ifdef __cplusplus
}
#endif
