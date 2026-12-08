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

// PE images mapped from their files: headers, and the COFF symbol table MinGW linkers leave in them.
#pragma once

#include <windows.h>

#include "base.h"

// The NT headers of the image mapped at base, or NULL if it is not well formed. On success the
// optional header up to the data directories, and the section headers, lie within the file.
IMAGE_NT_HEADERS *pe_nt_headers(BYTE *base, SIZE_T size);

// The preferred image base, from the file: the ImageBase in memory changes.
DWORD64 pe_image_base(const IMAGE_NT_HEADERS *nt);

typedef struct PeSymbolTable {
    IMAGE_SYMBOL *symbols;
    DWORD count;
    const char *strings;   // NULL when the string table is missing or malformed
    DWORD strings_size;
} PeSymbolTable;

// The symbol table of an image pe_nt_headers accepted; false when there is none or it runs past
// the file.
bool pe_symbol_table(BYTE *base, SIZE_T size, IMAGE_NT_HEADERS *nt, PeSymbolTable *out);

// The string at offset in the string table, or NULL when it is out of bounds.
const char *pe_string(const PeSymbolTable *table, DWORD offset);

// The nearest function symbol at or below addr, an address at the preferred image base; name
// points into the image and is not terminated. Symbols for which there is no DWARF still appear
// there. image names the file for debug output.
bool pe_find_symbol(BYTE *base, SIZE_T size, IMAGE_NT_HEADERS *nt, const wchar_t *image, DWORD64 addr,
    const char **name, int *name_len, DWORD64 *displacement);
