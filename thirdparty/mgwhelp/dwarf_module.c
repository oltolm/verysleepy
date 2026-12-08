/*
 * Copyright (C) 2013-2025 Hannes Domani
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include <dwarf.h>
#include <libdwarf.h>

#include "dwarf_module.h"
#include "dwarf_pe.h"

typedef struct Range {
    Dwarf_Addr low, high;
} Range;

// A compilation unit; its lines and files are read on the first lookup that needs them.
typedef struct Unit {
    Dwarf_Off offset;
    Dwarf_Addr low, high;
    Dwarf_Addr base;
    Dwarf_Line *lines;
    Dwarf_Signed line_count;   // -1 until read
    Dwarf_Line_Context line_context;
    int fileno_offs;
    char **files;              // in the module's arena
    Dwarf_Signed file_count;   // -1 until read
    int range_count;
    Range *ranges COUNTED_BY(range_count);
} Unit;

struct DwarfModule {
    Arena arena;   // the module, and what libdwarf's PE object keeps
    Dwarf_Debug dbg;
    Dwarf_Addr image_base_dbg;
    ARRAY(Unit) units;
};

// One lookup, as it walks out from the innermost inlined function.
typedef struct Lookup {
    Dwarf_Addr ptr;    // addr at the preferred image base
    Dwarf_Addr low;    // the unit's base
    uint64_t addr;
    uint64_t base_offs;
    char **files;
    int file_count;
    int fileno_offs;
    int fileno;        // the frame's file and line
    unsigned lineno;
    Dwarf_Addr lineaddr;
    DwarfFrames *frames;
    Arena *scratch;    // the DIEs it reads
    Err err;           // the first failure; later frames are dropped
} Lookup;

// The ranges of die: DWARF 4 ranges, or a DWARF 5 range list, read into arena.
static int die_ranges(Dwarf_Debug dbg, Arena *arena, Dwarf_Die die, Dwarf_Half *version, Dwarf_Ranges **ranges,
    Dwarf_Signed *range_count, Dwarf_Rnglists_Head *rnglists, Dwarf_Unsigned *rnglist_count)
{
    Dwarf_Attribute attr;
    int res = dwarf_attr(die, DW_AT_ranges, arena, &attr, NULL);
    if (res != DW_DLV_OK)
        return res;

    Dwarf_Off offset;
    Dwarf_Half offset_size;
    res = dwarf_global_formref(attr, &offset, NULL);
    if (res == DW_DLV_OK)
        res = dwarf_get_version_of_die(die, version, &offset_size);
    if (res == DW_DLV_OK) {
        if (*version <= 4) {
            res = dwarf_get_ranges_b(dbg, offset, die, NULL, arena, ranges, range_count, NULL, NULL);
        } else {
            Dwarf_Unsigned global_offset;
            *rnglists = 0;
            res = dwarf_rnglists_get_rle_head(attr, 0, offset, arena, rnglists, rnglist_count, &global_offset, NULL);
        }
    }
    return res;
}

// high is 0 when die has only low_pc.
static int die_low_high_pc(Dwarf_Die die, Dwarf_Addr *low, Dwarf_Addr *high)
{
    int res = dwarf_lowpc(die, low, NULL);
    if (res != DW_DLV_OK)
        return res;

    Dwarf_Half form;
    enum Dwarf_Form_Class class;
    if (dwarf_highpc_b(die, high, &form, &class, NULL) != DW_DLV_OK) {
        *high = 0;
        return DW_DLV_OK;
    }
    if (class != DW_FORM_CLASS_ADDRESS)
        *high += *low;
    return DW_DLV_OK;
}

// The entry of die: the start of the range containing an address isn't necessarily it, as for
// functions split into hot and cold parts. base is low_pc, or the start of the first range.
static Dwarf_Addr die_entry_pc(Arena *scratch, Dwarf_Die die, Dwarf_Addr base)
{
    Dwarf_Attribute attr;
    if (dwarf_attr(die, DW_AT_entry_pc, scratch, &attr, NULL) != DW_DLV_OK)
        return base;

    Dwarf_Addr entry = base;
    Dwarf_Half form;
    if (dwarf_whatform(attr, &form, NULL) == DW_DLV_OK) {
        switch (form) {
        case DW_FORM_addr:
        case DW_FORM_addrx:
        case DW_FORM_addrx1:
        case DW_FORM_addrx2:
        case DW_FORM_addrx3:
        case DW_FORM_addrx4:
        case DW_FORM_GNU_addr_index:
            if (dwarf_formaddr(attr, &entry, NULL) != DW_DLV_OK)
                entry = base;
            break;

        // DWARF 5: a constant is an offset from the base.
        case DW_FORM_data1:
        case DW_FORM_data2:
        case DW_FORM_data4:
        case DW_FORM_data8:
        case DW_FORM_udata: {
            Dwarf_Unsigned offset;
            if (base && dwarf_formudata(attr, &offset, NULL) == DW_DLV_OK)
                entry = base + offset;
            break;
        }
        }
    }
    return entry;
}

// The DIE a reference attribute of die names, in arena.
static int die_by_ref(Dwarf_Debug dbg, Arena *arena, Dwarf_Die die, Dwarf_Half attr_num, Dwarf_Die *out)
{
    Dwarf_Attribute attr;
    int res = dwarf_attr(die, attr_num, arena, &attr, NULL);
    if (res != DW_DLV_OK)
        return res;

    Dwarf_Off offset;
    res = dwarf_global_formref(attr, &offset, NULL);
    if (res == DW_DLV_OK)
        res = dwarf_offdie_b(dbg, offset, 1, arena, out, NULL);
    return res;
}

// The function name of die, or of the DIE it is an instance or the definition of, which is read
// into scratch; NULL when there is none. It is in a string section.
static char *func_name(Dwarf_Debug dbg, Arena *scratch, Dwarf_Die die)
{
    char *name;
    if (dwarf_diename(die, &name, NULL) == DW_DLV_OK)
        return name;

    name = NULL;
    Dwarf_Die link;
    if (die_by_ref(dbg, scratch, die, DW_AT_abstract_origin, &link) == DW_DLV_OK
        || die_by_ref(dbg, scratch, die, DW_AT_specification, &link) == DW_DLV_OK)
        name = func_name(dbg, scratch, link);
    return name;
}

// Appends the frame of die, a function that contains the address and starts at or after first:
// its name, and the file and line l has reached in it.
static void push_frame(Dwarf_Debug dbg, Dwarf_Die die, Lookup *l, Dwarf_Addr first)
{
    if (l->err != OK)
        return;

    DwarfFrame f = { .line = l->lineno };
    Dwarf_Addr entry = die_entry_pc(l->scratch, die, first);
    f.function_addr = entry ? entry - l->base_offs : 0;
    if (f.function_addr)
        f.offset_addr = l->addr - f.function_addr;
    // DWARF doesn't store where the code of a call line starts.
    f.line_addr = l->lineaddr ? l->lineaddr - l->base_offs : 0;
    if (f.line_addr)
        f.line_offset_addr = l->addr - f.line_addr;

    Arena *a = l->frames->arena;
    char *name = func_name(dbg, l->scratch, die);
    int name_len = 0;
    if (name)
        while (name[name_len])
            name_len++;
    char *function = ARENA_NEW(a, char, name_len + 1);
    if (function)
        mem_copy(function, name, (size_t)name_len);

    const char *file = l->files[l->fileno];
    int n = MultiByteToWideChar(CP_ACP, 0, file, -1, NULL, 0);
    wchar_t *file_w = ARENA_NEW(a, wchar_t, n > 0 ? n : 1);
    if (!function || !file_w) {
        l->err = ERR_FULL;
        return;
    }
    if (n > 0)
        MultiByteToWideChar(CP_ACP, 0, file, -1, file_w, n);
    f.function = function;
    f.file = file_w;
    l->err = array_push(l->frames, f);
}

// Appends the frame of die if it is a function containing the address; for an inlined one, the
// call site becomes the file and line of the next frame out. True when the walk stops.
static bool find_inlined(Dwarf_Debug dbg, Dwarf_Die die, Lookup *l)
{
    Dwarf_Half tag;
    if (dwarf_tag(die, &tag, NULL) != DW_DLV_OK || (tag != DW_TAG_inlined_subroutine && tag != DW_TAG_subprogram))
        return false;

    Dwarf_Addr low, high;
    Dwarf_Addr first = 0;
    if (die_low_high_pc(die, &low, &high) == DW_DLV_OK && high) {
        if (l->ptr < low || l->ptr >= high)
            return false;
        first = low;
    } else {
        Dwarf_Half version;
        Dwarf_Signed range_count;
        Dwarf_Ranges *ranges;
        Dwarf_Rnglists_Head rnglists;
        Dwarf_Unsigned rnglist_count;
        if (die_ranges(dbg, l->scratch, die, &version, &ranges, &range_count, &rnglists, &rnglist_count)
            != DW_DLV_OK)
            return false;

        bool found = false;
        if (version <= 4) {
            Dwarf_Addr base = l->low;
            for (Dwarf_Signed i = 0; i < range_count && !found; i++) {
                Dwarf_Ranges *r = ranges + i;
                if (r->dwr_type == DW_RANGES_END)
                    continue;
                if (r->dwr_type != DW_RANGES_ENTRY) {
                    base = r->dwr_addr2;
                    continue;
                }
                low = r->dwr_addr1 + base;
                high = r->dwr_addr2 + base;
                if (!first)
                    first = low;
                found = l->ptr >= low && l->ptr < high;
            }
        } else {
            for (Dwarf_Unsigned i = 0; i < rnglist_count && !found; i++) {
                unsigned entry_len = 0;
                unsigned code = 0;
                Dwarf_Bool debug_addr_unavailable = 0;
                if (dwarf_get_rnglists_entry_fields_a(rnglists, i, &entry_len, &code, NULL, NULL,
                        &debug_addr_unavailable, &low, &high, NULL) != DW_DLV_OK
                    || code == DW_RLE_end_of_list)
                    break;
                if (code == DW_RLE_base_addressx || code == DW_RLE_base_address || debug_addr_unavailable)
                    continue;
                if (!first)
                    first = low;
                found = l->ptr >= low && l->ptr < high;
            }
        }
        if (!found)
            return false;
    }

    if (tag == DW_TAG_subprogram) {
        push_frame(dbg, die, l, first);
        return true;
    }

    Dwarf_Attribute call_file, call_line;
    if (dwarf_attr(die, DW_AT_call_file, l->scratch, &call_file, NULL) != DW_DLV_OK
        || dwarf_attr(die, DW_AT_call_line, l->scratch, &call_line, NULL) != DW_DLV_OK)
        return true;

    Dwarf_Unsigned fileno, lineno;
    if (dwarf_formudata(call_file, &fileno, NULL) == DW_DLV_OK && dwarf_formudata(call_line, &lineno, NULL) == DW_DLV_OK
        && (int)fileno + l->fileno_offs >= 0 && (int)fileno + l->fileno_offs < l->file_count) {
        push_frame(dbg, die, l, first);
        l->fileno = (int)fileno + l->fileno_offs;
        l->lineno = (unsigned)lineno;
        l->lineaddr = 0;
    }
    return true;
}

// find_inlined on every DIE below die, children before their parent. True when the walk stops.
// What a child's subtree reads is given back before its sibling is read.
static bool walk_children(Dwarf_Debug dbg, Dwarf_Die die, Lookup *l)
{
    Dwarf_Die child;
    if (dwarf_child(die, l->scratch, &child, NULL) != DW_DLV_OK)
        return false;

    for (;;) {
        {
            ARENA_SCOPE(subtree, l->scratch);
            bool stop_children = walk_children(dbg, child, l);
            bool stop = find_inlined(dbg, child, l);
            if (stop_children || stop)
                return true;
        }
        if (dwarf_siblingof_b(dbg, child, 1, l->scratch, &child, NULL) != DW_DLV_OK)
            return false;
    }
}

Err dwarf_module_find_frames(DwarfModule *m, uint64_t load_base, uint64_t addr, DwarfFrames *frames)
{
    Dwarf_Debug dbg = m->dbg;
    uint64_t base_offs = load_base && m->image_base_dbg ? m->image_base_dbg - load_base : 0;
    uint64_t ptr = addr + base_offs;
    SCRATCH(scratch);
    if (scratch_begin(&frames->arena, 1, &scratch) != OK)
        return ERR_FULL;

    for (int j = 0; j < m->units.count; j++) {
        Unit *u = &m->units.items[j];
        if (u->high && (ptr < u->low || ptr >= u->high))
            continue;
        int k = 0;
        while (k < u->range_count && !(ptr >= u->ranges[k].low && ptr < u->ranges[k].high))
            k++;
        if (u->range_count && k == u->range_count)
            continue;

        ARENA_SCOPE(unit_scope, scratch.arena);
        Dwarf_Die die;
        if (!u->offset || dwarf_offdie_b(dbg, u->offset, 1, scratch.arena, &die, NULL) != DW_DLV_OK)
            continue;

        if (u->line_count < 0) {
            Dwarf_Unsigned version = 0;
            Dwarf_Small table_count = 0;
            Dwarf_Line_Context context = NULL;
            Dwarf_Line *lines = NULL;
            Dwarf_Signed line_count = 0;
            if (dwarf_srclines_b(die, &version, &table_count, &context, NULL) != DW_DLV_OK || table_count != 1
                || dwarf_srclines_from_linecontext(context, &lines, &line_count, NULL) != DW_DLV_OK) {
                dwarf_srclines_dealloc_b(context);
                lines = NULL;
                line_count = 0;
                context = NULL;
            }
            u->lines = lines;
            u->line_count = line_count;
            u->line_context = context;
            u->fileno_offs = version >= 5 ? 0 : -1;
        }

        // The last row at or before ptr in its sequence.
        Dwarf_Unsigned srcfileno = 0;
        Dwarf_Unsigned lineno = 0;
        Dwarf_Addr lineaddr = 0;
        if (u->lines) {
            bool on_end = true;
            Dwarf_Addr prev = 0;
            for (Dwarf_Signed c = 0; c < u->line_count; c++) {
                Dwarf_Addr at;
                if (dwarf_lineaddr(u->lines[c], &at, NULL) != DW_DLV_OK)
                    break;
                if (on_end || at <= ptr || prev > ptr) {
                    Dwarf_Bool end_sequence;
                    if (dwarf_lineendsequence(u->lines[c], &end_sequence, NULL) != DW_DLV_OK)
                        break;
                    on_end = end_sequence;
                    prev = at;
                    continue;
                }
                dwarf_lineaddr(u->lines[c - 1], &lineaddr, NULL);
                dwarf_line_srcfileno(u->lines[c - 1], &srcfileno, NULL);
                dwarf_lineno(u->lines[c - 1], &lineno, NULL);
                break;
            }
        }

        int file_index = (int)srcfileno + u->fileno_offs;
        if (file_index >= 0 && lineno && u->file_count < 0) {
            char **files;
            Dwarf_Signed file_count;
            if (dwarf_srcfiles(die, &m->arena, &files, &file_count, NULL) != DW_DLV_OK) {
                files = NULL;
                file_count = 0;
            }
            u->files = files;
            u->file_count = file_count;
        }

        bool found = file_index >= 0 && lineno && u->files;
        Err err = OK;
        if (found && file_index < u->file_count) {
            Lookup l = {
                .ptr = ptr,
                .low = u->base,
                .addr = addr,
                .base_offs = base_offs,
                .files = u->files,
                .file_count = (int)u->file_count,
                .fileno_offs = u->fileno_offs,
                .fileno = file_index,
                .lineno = (unsigned)lineno,
                .lineaddr = lineaddr,
                .frames = frames,
                .scratch = scratch.arena,
            };
            walk_children(dbg, die, &l);
            err = l.err;
        }
        if (found)
            return err;
    }
    return OK;
}

DwarfModule *dwarf_module_open(BYTE *base, SIZE_T size, const wchar_t *image, uint64_t image_base)
{
    SCRATCH(scratch);
    Arena a;
    if (scratch_begin(NULL, 0, &scratch) != OK || arena_init(&a, 256 << 20) != OK)
        return NULL;
    DwarfModule *m = ARENA_NEW(&a, DwarfModule, 1);   // the first push of a fresh arena fits
    m->arena = a;
    Dwarf_Error error = NULL;
    int res = pe_dwarf_open(&m->arena, base, size, image, &m->dbg, &error);
    if (res != DW_DLV_OK) {
        if (res == DW_DLV_ERROR)
            dwarf_dealloc_error(NULL, error);
        a = m->arena;   // m lives in it
        arena_release(&a);
        return NULL;
    }
    m->image_base_dbg = image_base;
    Dwarf_Debug dbg = m->dbg;
    array_init(&m->units, &m->arena);

    for (;;) {
        Dwarf_Unsigned next_cu_header;
        if (dwarf_next_cu_header_d(dbg, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &next_cu_header, NULL, NULL)
            != DW_DLV_OK)
            break;
        ARENA_SCOPE(unit_scope, scratch.arena);
        Dwarf_Die die;
        if (dwarf_siblingof_b(dbg, 0, 1, scratch.arena, &die, NULL) != DW_DLV_OK)
            continue;

        Unit u = { .line_count = -1, .fileno_offs = -1, .file_count = -1 };
        if (dwarf_dieoffset(die, &u.offset, NULL) != DW_DLV_OK)
            u.offset = 0;

        int res = die_low_high_pc(die, &u.low, &u.high);
        u.base = res == DW_DLV_OK ? u.low : 0;
        if (res != DW_DLV_OK || !u.high) {
            if (res != DW_DLV_OK)
                u.low = 0;
            u.high = 0;

            // The unit's extent and its ranges.
            Dwarf_Half version;
            Dwarf_Signed range_count;
            Dwarf_Ranges *ranges;
            Dwarf_Rnglists_Head rnglists;
            Dwarf_Unsigned rnglist_count;
            if (die_ranges(dbg, scratch.arena, die, &version, &ranges, &range_count, &rnglists, &rnglist_count)
                == DW_DLV_OK) {
                if (version <= 4) {
                    Dwarf_Addr base = u.base;
                    u.ranges = ARENA_NEW(&m->arena, Range, range_count);
                    for (Dwarf_Signed i = 0; u.ranges && i < range_count; i++) {
                        Dwarf_Ranges *r = ranges + i;
                        if (r->dwr_type == DW_RANGES_END)
                            continue;
                        if (r->dwr_type != DW_RANGES_ENTRY) {
                            base = r->dwr_addr2;
                            continue;
                        }
                        Dwarf_Addr low = r->dwr_addr1 + base;
                        Dwarf_Addr high = r->dwr_addr2 + base;
                        if (!low)
                            continue;
                        if (!u.low || low < u.low)
                            u.low = low;
                        if (high > u.high)
                            u.high = high;
                        u.range_count++;
                        u.ranges[u.range_count - 1] = (Range){ low, high };
                    }
                } else {
                    u.ranges = ARENA_NEW(&m->arena, Range, rnglist_count);
                    for (Dwarf_Unsigned i = 0; u.ranges && i < rnglist_count; i++) {
                        unsigned entry_len = 0;
                        unsigned code = 0;
                        Dwarf_Unsigned raw_low = 0, raw_high = 0;
                        Dwarf_Unsigned low = 0, high = 0;
                        Dwarf_Bool debug_addr_unavailable = 0;
                        if (dwarf_get_rnglists_entry_fields_a(rnglists, i, &entry_len, &code, &raw_low, &raw_high,
                                &debug_addr_unavailable, &low, &high, NULL) != DW_DLV_OK
                            || code == DW_RLE_end_of_list)
                            break;
                        if (code == DW_RLE_base_addressx || code == DW_RLE_base_address || debug_addr_unavailable
                            || !low)
                            continue;
                        if (!u.low || low < u.low)
                            u.low = low;
                        if (high > u.high)
                            u.high = high;
                        u.range_count++;
                        u.ranges[u.range_count - 1] = (Range){ low, high };
                    }
                }
            }
        }

        if (array_push(&m->units, u) != OK)
            break;
    }
    return m;
}

void dwarf_module_close(DwarfModule *m)
{
    if (!m)
        return;
    for (int j = 0; j < m->units.count; j++) {
        Unit *u = &m->units.items[j];
        if (u->lines)
            dwarf_srclines_dealloc_b(u->line_context);
    }
    pe_dwarf_close(m->dbg);
    Arena a = m->arena;   // m lives in it
    arena_release(&a);
}
