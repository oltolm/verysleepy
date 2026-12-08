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

#include "pe.h"
#include "text.h"

IMAGE_NT_HEADERS *pe_nt_headers(BYTE *base, SIZE_T size)
{
    if (!base || size < sizeof(IMAGE_DOS_HEADER))
        return NULL;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0)
        return NULL;

    // Signature, file header, and the optional header's magic.
    uint64_t nt_offset = (DWORD)dos->e_lfanew;
    if (nt_offset + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + sizeof(WORD) > size)
        return NULL;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + nt_offset);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return NULL;

    size_t optional_size;
    switch (nt->OptionalHeader.Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        optional_size = offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory);
        break;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        optional_size = offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
        break;
    default:
        return NULL;
    }
    if (nt->FileHeader.SizeOfOptionalHeader < optional_size)
        return NULL;

    uint64_t sections = nt_offset + offsetof(IMAGE_NT_HEADERS, OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader;
    uint64_t sections_end = sections + (uint64_t)nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER);
    if (sections_end > size)
        return NULL;
    return nt;
}

DWORD64 pe_image_base(const IMAGE_NT_HEADERS *nt)
{
    switch (nt->OptionalHeader.Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        return ((const IMAGE_OPTIONAL_HEADER32 *)&nt->OptionalHeader)->ImageBase;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        return ((const IMAGE_OPTIONAL_HEADER64 *)&nt->OptionalHeader)->ImageBase;
    default:
        return 0;
    }
}

bool pe_symbol_table(BYTE *base, SIZE_T size, IMAGE_NT_HEADERS *nt, PeSymbolTable *out)
{
    *out = (PeSymbolTable){ 0 };
    DWORD pointer = nt->FileHeader.PointerToSymbolTable;
    DWORD count = nt->FileHeader.NumberOfSymbols;
    if (pointer == 0)
        return false;
    uint64_t symbols_end = (uint64_t)pointer + (uint64_t)count * sizeof(IMAGE_SYMBOL);
    if (symbols_end > size)
        return false;
    out->symbols = (IMAGE_SYMBOL *)(base + pointer);
    out->count = count;

    // The string table follows: its size first, counting the size field itself.
    DWORD strings_size;
    if (symbols_end + sizeof strings_size <= size) {
        mem_copy(&strings_size, base + symbols_end, sizeof strings_size);
        if (strings_size >= sizeof strings_size && symbols_end + strings_size <= size) {
            out->strings = (const char *)(base + symbols_end);
            out->strings_size = strings_size;
        }
    }
    return true;
}

const char *pe_string(const PeSymbolTable *table, DWORD offset)
{
    if (!table->strings || offset >= table->strings_size)
        return NULL;
    const char *s = table->strings + offset;
    for (DWORD i = 0; i < table->strings_size - offset; i++)
        if (s[i] == 0)
            return s;
    return NULL;
}

// - https://msdn.microsoft.com/en-gb/library/ms809762.aspx
// - http://go.microsoft.com/fwlink/p/?linkid=84140
bool pe_find_symbol(BYTE *base, SIZE_T size, IMAGE_NT_HEADERS *nt, const wchar_t *image, DWORD64 addr,
    const char **name, int *name_len, DWORD64 *displacement)
{
    PeSymbolTable table;
    if (!pe_symbol_table(base, size, nt, &table)) {
        if (nt->FileHeader.PointerToSymbolTable != 0)
            OUTPUT_DEBUG("%ls - symbol table extends beyond image size", image);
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
            s = pe_string(&table, sym->N.Name.Long);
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
