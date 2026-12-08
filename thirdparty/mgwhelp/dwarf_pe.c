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

#include <stddef.h>
#include <stdint.h>

#include "libdwarf_private.h"
#include "dwarf.h"
#include "libdwarf.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"  // Dwarf_Debug_s

#include "dwarf_pe.h"
#include "pe.h"
#include "text.h"

// The image (or debug file) libdwarf reads.
typedef struct PeObject {
    SIZE_T size;
    BYTE *base;
    bool own_view;   // base is a view of a debug file this object unmaps
    IMAGE_NT_HEADERS *nt;
    IMAGE_SECTION_HEADER *sections;
    // Section names, NUL-terminated, long names looked up in the string table.
    int name_count;
    const char **names COUNTED_BY(name_count);
    Dwarf_Obj_Access_Interface_a intfc;
} PeObject;

static int pe_get_section_info(void *obj, Dwarf_Unsigned index, Dwarf_Obj_Access_Section_a *out, int *error)
{
    (void)error;
    PeObject *o = obj;
    out->as_addr = 0;
    if (index == 0) {
        // Other object formats keep ELF's empty section 0.
        out->as_size = 0;
        out->as_name = "";
    } else {
        IMAGE_SECTION_HEADER *s = o->sections + index - 1;
        Dwarf_Unsigned size = s->SizeOfRawData;
        if (s->Misc.VirtualSize < size)
            size = s->Misc.VirtualSize;
        // Don't let a truncated file send libdwarf past its end.
        if (s->PointerToRawData >= o->size)
            size = 0;
        else if (size > o->size - s->PointerToRawData)
            size = o->size - s->PointerToRawData;
        out->as_size = size;
        out->as_name = o->names[index - 1];
    }
    out->as_link = 0;
    out->as_info = 0;
    out->as_addralign = 0;
    out->as_entrysize = 0;
    return DW_DLV_OK;
}

static Dwarf_Small pe_get_byte_order(void *obj)
{
    (void)obj;
    return DW_END_little;
}

static Dwarf_Small pe_get_length_pointer_size(void *obj)
{
    PeObject *o = obj;
    switch (o->nt->OptionalHeader.Magic) {
    case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
        return 4;
    case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        return 8;
    default:
        return 0;
    }
}

static Dwarf_Unsigned pe_get_filesize(void *obj)
{
    return ((PeObject *)obj)->size;
}

static Dwarf_Unsigned pe_get_section_count(void *obj)
{
    return ((PeObject *)obj)->nt->FileHeader.NumberOfSections + 1;
}

static int pe_load_section(void *obj, Dwarf_Unsigned index, Dwarf_Small **out, int *error)
{
    (void)error;
    PeObject *o = obj;
    if (index == 0)
        return DW_DLV_NO_ENTRY;
    IMAGE_SECTION_HEADER *s = o->sections + index - 1;
    if (s->PointerToRawData >= o->size)
        return DW_DLV_NO_ENTRY;
    *out = o->base + s->PointerToRawData;
    return DW_DLV_OK;
}

static const Dwarf_Obj_Access_Methods_a pe_methods = {
    .om_get_section_info = pe_get_section_info,
    .om_get_byte_order = pe_get_byte_order,
    .om_get_length_size = pe_get_length_pointer_size,
    .om_get_pointer_size = pe_get_length_pointer_size,
    .om_get_filesize = pe_get_filesize,
    .om_get_section_count = pe_get_section_count,
    .om_load_section = pe_load_section,
};

// A separate debug file checked against the CRC-32 its .gnu_debuglink records, as binutils
// computes it. https://sourceware.org/gdb/current/onlinedocs/gdb.html/Separate-Debug-Files.html
static bool debuglink_crc_matches(const BYTE *data, SIZE_T size, uint32_t expected)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xedb88320U ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t crc = 0xffffffffU;
    for (SIZE_T i = 0; i < size; ++i)
        crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return ~crc == expected;
}

// A whole file mapped for reading, or NULL.
static BYTE *map_file(const wchar_t *path, SIZE_T *size)
{
    HANDLE file DEFER(defer_close_handle) =
        CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE)
        return NULL;
    LARGE_INTEGER file_size;
    if (!GetFileSizeEx(file, &file_size) || file_size.QuadPart <= 0 || (ULONGLONG)file_size.QuadPart > (SIZE_T)-1)
        return NULL;
    HANDLE mapping DEFER(defer_close_handle) = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!mapping)
        return NULL;
    // The view keeps the mapping alive.
    BYTE *base = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (base)
        *size = (SIZE_T)file_size.QuadPart;
    return base;
}

static int open_object(Arena *a, BYTE *base, SIZE_T size, bool own_view, const wchar_t *image,
    Dwarf_Debug *ret_dbg, Dwarf_Error *error);

// The DWARF of the debug file a .gnu_debuglink section names, looked for beside the image and in
// its .debug directory; DW_DLV_NO_ENTRY when there is none that matches.
static int open_debuglink(Arena *a, const char *data, Dwarf_Unsigned data_size, const wchar_t *image,
    Dwarf_Debug *ret_dbg)
{
    // A file name, padded to 4 bytes, then the CRC-32 of the debug file.
    size_t name_len = 0;
    while (name_len < data_size && data[name_len])
        name_len++;
    if (name_len == data_size)
        return DW_DLV_NO_ENTRY;
    size_t crc_offset = (name_len + 4) & ~(size_t)3;
    bool have_crc = crc_offset + sizeof(uint32_t) <= data_size;
    uint32_t crc = 0;
    if (have_crc)
        mem_copy(&crc, data + crc_offset, sizeof crc);

    Str image_str = str_from_win32(image, PATH_CAP);
    int dir_len = 0;
    for (int i = 0; i < image_str.len; i++)
        if (image_str.chars[i] == L'\\' || image_str.chars[i] == L'/' || image_str.chars[i] == L':')
            dir_len = i + 1;
    static const Str subdirs[] = { STR_INIT(L""), STR_INIT(L".debug\\") };
    for (int d = 0; d < COUNTOF(subdirs); d++) {
        Path path;
        if (path_set(&path, str_sub(image_str, 0, dir_len)) != OK || subdirs[d].len >= PATH_CAP - path.len)
            return DW_DLV_NO_ENTRY;
        mem_copy(path.chars + path.len, subdirs[d].chars, (size_t)subdirs[d].len * sizeof(wchar_t));
        path.len += subdirs[d].len;
        int n = MultiByteToWideChar(CP_UTF8, 0, data, (int)name_len, path.chars + path.len, PATH_CAP - 1 - path.len);
        if (n <= 0)
            return DW_DLV_NO_ENTRY;
        path.len += n;
        const wchar_t *debug_image = path_cstr(&path);

        SIZE_T debug_size = 0;
        BYTE *debug_base = map_file(debug_image, &debug_size);
        if (!debug_base) {
            OUTPUT_DEBUG("%ls - not found", debug_image);
            continue;
        }
        if (have_crc && !debuglink_crc_matches(debug_base, debug_size, crc)) {
            OUTPUT_DEBUG("%ls - CRC mismatch", debug_image);
            UnmapViewOfFile(debug_base);
            continue;
        }
        // The image's own DWARF is tried next, so this error goes.
        Dwarf_Error debug_error = NULL;
        int res = open_object(a, debug_base, debug_size, true, debug_image, ret_dbg, &debug_error);
        if (res == DW_DLV_ERROR)
            dwarf_dealloc_error(NULL, debug_error);
        return res;
    }
    return DW_DLV_NO_ENTRY;
}

// Opens the DWARF of the image mapped at base, unmapping it when done if own_view. On failure a
// is as it was.
static int open_object(Arena *a, BYTE *base, SIZE_T size, bool own_view, const wchar_t *image,
    Dwarf_Debug *ret_dbg, Dwarf_Error *error)
{
    size_t mark = arena_mark(a);
    int res = DW_DLV_ERROR;
    PeObject *o = ARENA_NEW(a, PeObject, 1);
    if (!o)
        goto fail;
    o->base = base;
    o->size = size;
    o->own_view = own_view;

    o->nt = pe_nt_headers(base, size);
    if (!o->nt) {
        OUTPUT_DEBUG("%ls - not a valid PE image", image);
        goto fail;
    }
    o->sections = IMAGE_FIRST_SECTION(o->nt);

    PeSymbolTable symbols;
    if (!pe_symbol_table(base, size, o->nt, &symbols) && o->nt->FileHeader.PointerToSymbolTable != 0) {
        OUTPUT_DEBUG("%ls - symbol table extends beyond image size", image);
        goto fail;
    }

    // Names are 8 bytes, not necessarily terminated. Longer ones, as DWARF sections have, are
    // "/<offset>" into the string table.
    int count = o->nt->FileHeader.NumberOfSections;
    o->names = ARENA_NEW(a, const char *, count);
    if (!o->names)
        goto fail;
    o->name_count = count;
    for (int i = 0; i < count; i++) {
        const char *raw = (const char *)o->sections[i].Name;
        int len = 0;
        while (len < IMAGE_SIZEOF_SHORT_NAME && raw[len])
            len++;
        const char *name = NULL;
        if (len > 1 && raw[0] == '/') {
            DWORD offset = 0;
            for (int k = 1; k < len && raw[k] >= '0' && raw[k] <= '9'; k++)
                offset = offset * 10 + (DWORD)(raw[k] - '0');
            name = pe_string(&symbols, offset);
        }
        if (!name) {
            char *copy = ARENA_NEW(a, char, len + 1);
            if (!copy)
                goto fail;
            mem_copy(copy, raw, (size_t)len);
            name = copy;
        }
        o->names[i] = name;
    }

    // https://sourceware.org/gdb/onlinedocs/gdb/Separate-Debug-Files.html
    res = DW_DLV_NO_ENTRY;
    for (int i = 0; i < count; i++) {
        static const char debuglink[] = ".gnu_debuglink";
        const char *name = o->names[i];
        int k = 0;
        while (debuglink[k] && name[k] == debuglink[k])
            k++;
        if (debuglink[k] || name[k])
            continue;
        Dwarf_Obj_Access_Section_a info = { 0 };
        int err = 0;
        (void)pe_get_section_info(o, (Dwarf_Unsigned)i + 1, &info, &err);
        Dwarf_Small *data;
        if (info.as_size && pe_load_section(o, (Dwarf_Unsigned)i + 1, &data, &err) == DW_DLV_OK)
            res = open_debuglink(a, (const char *)data, info.as_size, image, ret_dbg);
        break;
    }
    if (res == DW_DLV_OK) {
        // The debug file's object lies above o, which stays unused.
        if (own_view)
            UnmapViewOfFile(base);
        return res;
    }

    o->intfc.ai_object = o;
    o->intfc.ai_methods = &pe_methods;
    res = dwarf_object_init_b(&o->intfc, NULL, NULL, DW_GROUPNUMBER_ANY, ret_dbg, error);
    if (res == DW_DLV_OK)
        return res;

    // No DWARF, yet a PE file MinGW's linker wrote. See http://reverseengineering.stackexchange.com/a/1826
    IMAGE_OPTIONAL_HEADER *optional = &o->nt->OptionalHeader;
    if (optional->MajorLinkerVersion == 2 && optional->MinorLinkerVersion >= 21)
        OUTPUT_DEBUG("%ls - no dwarf symbols", image);
fail:
    if (own_view)
        UnmapViewOfFile(base);
    arena_reset(a, mark);
    return res;
}

int pe_dwarf_open(Arena *a, BYTE *base, SIZE_T size, const wchar_t *image, Dwarf_Debug *ret_dbg, Dwarf_Error *error)
{
    return open_object(a, base, size, false, image, ret_dbg, error);
}

int pe_dwarf_close(Dwarf_Debug dbg)
{
    PeObject *o = dbg->de_obj_file->ai_object;
    // libdwarf finishes before the object it reads from goes.
    int res = dwarf_object_finish(dbg);
    if (o->own_view)
        UnmapViewOfFile(o->base);
    return res;
}
