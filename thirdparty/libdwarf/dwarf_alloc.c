/*
  Copyright (C) 2000-2005 Silicon Graphics, Inc.  All Rights Reserved.
  Portions Copyright (C) 2007-2022  David Anderson. All Rights Reserved.

  This program is free software; you can redistribute it
  and/or modify it under the terms of version 2.1 of the
  GNU Lesser General Public License as published by the Free
  Software Foundation.

  This program is distributed in the hope that it would be
  useful, but WITHOUT ANY WARRANTY; without even the implied
  warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
  PURPOSE.

  Further, this software is distributed without any warranty
  that it is free of the rightful claim of any third person
  regarding infringement or the like.  Any license provided
  herein, whether implied or otherwise, applies only to this
  software file.  Patent licenses, if any, provided herein
  do not apply to combinations of this program with other
  software, or any other product whatsoever.

  You should have received a copy of the GNU Lesser General
  Public License along with this program; if not, write the
  Free Software Foundation, Inc., 51 Franklin Street - Fifth
  Floor, Boston MA 02110-1301, USA.

*/

/*  Every Dwarf_Debug has an arena holding it and all that
    _dwarf_get_alloc() hands out, from pools by size class, so
    dwarf_dealloc() makes the space reusable and dwarf_finish()
    releases it at once. Each allocation is preceded by a header
    linking it into the live list, whose destructors run at
    finish, and recording its type. */

#include <config.h>

#include <stdint.h>

#include "dwarf.h"
#include "libdwarf.h"
#include "libdwarf_private.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"
#include "dwarf_error.h"
#include "dwarf_alloc.h"
/*  These files are included to get the sizes
    of structs for malloc.
*/
#include "dwarf_util.h"
#include "dwarf_line.h"
#include "dwarf_global.h"
#include "dwarf_arange.h"
#include "dwarf_abbrev.h"
#include "dwarf_debugaddr.h"
#include "dwarf_die_deliv.h"
#include "dwarf_frame.h"
#include "dwarf_loc.h"
#include "dwarf_harmless.h"
#include "dwarf_tsearch.h"
#include "dwarf_gdbindex.h"
#include "dwarf_gnu_index.h"
#include "dwarf_xu_index.h"
#include "dwarf_macro5.h"
#include "dwarf_debugnames.h"
#include "dwarf_rnglists.h"
#include "dwarf_dsc.h"
#include "dwarf_string.h"
#include "dwarf_str_offsets.h"

#include "base.h"

/*  Some allocations are simple some not. These reduce
    the issue of determining which sort of thing to a simple
    test. See ia_multiply_count
    Usually when MULTIPLY_NO is set the count
    is 1, so MULTIPY_CT would work as well.  */
#define MULTIPLY_NO 0
#define MULTIPLY_CT 1
#define MULTIPLY_SP 2
/*  This translates into de_alloc_hdr into a per-instance size
    and allows room for a constructor/destructor pointer.
    Rearranging the DW_DLA values would break binary compatibility
    so that is not an option.
*/
struct ial_s {
    /*  In bytes, one struct instance.  */
    short ia_struct_size;

    /*  Not a count, but a MULTIPLY{_NO,_CT,_SP} value. */
    short ia_multiply_count;

    /*  When we really need a constructor/destructor
        these make applying such quite simple. */
    int (*specialconstructor) (Dwarf_Debug, void *);
    void (*specialdestructor) (void *);
};

/*  Used as a way to return meaningful errors when
    the arena is exhausted. Not normally used. */
struct Dwarf_Error_s _dwarf_failsafe_error = {
    DW_DLE_FAILSAFE_ERRVAL,
    0,
    1
};

static const
struct ial_s alloc_instance_basics[ALLOC_AREA_INDEX_TABLE_MAX] = {
    /* 0  none */
    { 1,MULTIPLY_NO, 0, 0},

    /* 0x1 x1 DW_DLA_STRING */
    { 1,MULTIPLY_CT, 0, 0},

    /* 0x2 DW_DLA_LOC */
    {1/* sizeof(Dwarf_Loc)*/,MULTIPLY_NO, 0, 0} ,

    /* x3 DW_DLA_LOCDESC */
    {1/* sizeof(Dwarf_Locdesc)*/,MULTIPLY_NO, 0, 0},

    /* 0x4 DW_DLA_ELLIST */ /* not used */
    { 1,MULTIPLY_NO, 0, 0},

    /* 0x5 DW_DLA_BOUNDS */ /* not used */
    { 1,MULTIPLY_NO, 0, 0},

    /* 0x6 DW_DLA_BLOCK */
    { sizeof(Dwarf_Block),MULTIPLY_NO,  0, 0},

    /* x7 DW_DLA_DEBUG */
    /* the actual dwarf_debug structure */
    { 1,MULTIPLY_NO, 0, 0} ,

    /* x8 DW_DLA_DIE */
    {sizeof(struct Dwarf_Die_s),MULTIPLY_NO, 0, 0},

    /* x9 DW_DLA_LINE */
    {sizeof(struct Dwarf_Line_s),MULTIPLY_NO, 0, 0},

    /* 0xa  10 DW_DLA_ATTR */
    {sizeof(struct Dwarf_Attribute_s),MULTIPLY_NO,  0, 0},

    /* 0xb DW_DLA_TYPE *//* not used */
    {1,MULTIPLY_NO,  0, 0},

    /* 0xc DW_DLA_SUBSCR *//* not used */
    {1,MULTIPLY_NO,  0, 0},

    /* 0xd 13 DW_DLA_GLOBAL */
    {sizeof(struct Dwarf_Global_s),MULTIPLY_NO,  0, 0},

    /* 0xe 14 DW_DLA_ERROR */
    {sizeof(struct Dwarf_Error_s),MULTIPLY_NO,  0,
        _dwarf_error_destructor},

    /* 0xf DW_DLA_LIST */
    {sizeof(Dwarf_Ptr),MULTIPLY_CT, 0, 0},

    /* 0x10 DW_DLA_LINEBUF */ /* not used */
    {1,MULTIPLY_NO, 0, 0},

    /* 0x11 17 DW_DLA_ARANGE */
    {sizeof(struct Dwarf_Arange_s),MULTIPLY_NO,  0, 0},

    /* 0x12 18 DW_DLA_ABBREV Used by dwarf_get_abbrev() */
    {sizeof(struct Dwarf_Abbrev_s),MULTIPLY_NO,  0, 0},

    /* 0x13 19 DW_DLA_FRAME_INSTR_HEAD */
    {sizeof(struct Dwarf_Frame_Instr_Head_s),MULTIPLY_NO,  0,
        _dwarf_frame_instr_destructor} ,

    /* 0x14  20 DW_DLA_CIE */
    {sizeof(struct Dwarf_Cie_s),MULTIPLY_NO,  0,
        _dwarf_cie_destructor},

    /* 0x15 DW_DLA_FDE */
    {sizeof(struct Dwarf_Fde_s),MULTIPLY_NO,  0,
        _dwarf_fde_destructor},

    /* 0x16 DW_DLA_LOC_BLOCK */
    {1 /*sizeof(Dwarf_Loc)*/,MULTIPLY_CT, 0, 0},

    /* 0x17 DW_DLA_FRAME_OP  UNUSED  */
    {sizeof(int),MULTIPLY_NO, 0, 0},

    /* 0x18 DW_DLA_FUNC UNUSED */
    {sizeof(struct Dwarf_Global_s),MULTIPLY_NO,  0, 0},

    /* 0x19 DW_DLA_UARRAY */
    {sizeof(Dwarf_Off),MULTIPLY_CT,  0, 0},

    /* 0x1a DW_DLA_VAR UNUSED  */
    {sizeof(struct Dwarf_Global_s),MULTIPLY_NO,  0, 0},

    /* 0x1b DW_DLA_WEAK UNUSED */
    {sizeof(struct Dwarf_Global_s),MULTIPLY_NO,  0, 0},

    /* 0x1c DW_DLA_ADDR */
    {1,MULTIPLY_SP, 0, 0},

    /* 0x1d DW_DLA_RANGES */
    {sizeof(Dwarf_Ranges),MULTIPLY_CT, 0,0 },

    /*  The following DW_DLA data types
        are known only inside libdwarf.  */

    /* 0x1e DW_DLA_ABBREV_LIST No longer alloc'd,
        just plain calloc instead.
        Found in each CU_Context  These
        form a singly-linked list. */
    { sizeof(struct Dwarf_Abbrev_List_s),MULTIPLY_NO, 0,0},

    /* 0x1f DW_DLA_CHAIN */
    {sizeof(struct Dwarf_Chain_s),MULTIPLY_NO, 0, 0},

    /* 0x20 DW_DLA_CU_CONTEXT */
    {sizeof(struct Dwarf_CU_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x21 DW_DLA_FRAME */
    {sizeof(struct Dwarf_Frame_s),MULTIPLY_NO,
        _dwarf_frame_constructor,
        _dwarf_frame_destructor},

    /* 0x22 DW_DLA_GLOBAL_CONTEXT */
    {sizeof(struct Dwarf_Global_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x23 DW_DLA_FILE_ENTRY */
    {sizeof(struct Dwarf_File_Entry_s),MULTIPLY_NO,  0, 0},

    /* 0x24 DW_DLA_LINE_CONTEXT */
    {sizeof(struct Dwarf_Line_Context_s),MULTIPLY_NO,
        _dwarf_line_context_constructor,
        _dwarf_line_context_destructor},

    /* 0x25 DW_DLA_LOC_CHAIN */
    {sizeof(struct Dwarf_Loc_Chain_s),MULTIPLY_NO,  0, 0},

    /*  0x26 0x26 DW_DLA_HASH_TABLE No longer used
        as dealloc or dwarf_get_alloc */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /*  The following really use Global struct: used to be
    unique struct per type, but now merged (11/99).  The
    opaque types are visible in the interface.
    The types  for
    DW_DLA_FUNC, DW_DLA_TYPENAME, DW_DLA_VAR, DW_DLA_WEAK
    also use the global types.  */

    /* 0x27 DW_DLA_FUNC_CONTEXT */
    {sizeof(struct Dwarf_Global_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x28 40 DW_DLA_TYPENAME_CONTEXT */
    {sizeof(struct Dwarf_Global_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x29 41 DW_DLA_VAR_CONTEXT */
    {sizeof(struct Dwarf_Global_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x2a 42 DW_DLA_WEAK_CONTEXT */
    {sizeof(struct Dwarf_Global_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x2b 43 DW_DLA_PUBTYPES_CONTEXT DWARF3 */
    {sizeof(struct Dwarf_Global_Context_s),MULTIPLY_NO,  0, 0},

    /* 0x2c 44 DW_DLA_HASH_TABLE_ENTRY. No longer used. */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x2d - 0x34 reserved */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x2e 46 reserved for future use  */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x2f 47  reserved for future use  */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x30 reserved for future internal use */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x31 reserved for future internal use */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x32 50 reserved for future internal use */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x33 51 reserved for future internal use */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x34 52 reserved for future internal use */
    {sizeof(int),MULTIPLY_NO,  0, 0},

    /* 0x35 53 Used starting July 2020 DW_DLA_GNU_INDEX_HEAD */
    {sizeof(struct Dwarf_Gnu_Index_Head_s),MULTIPLY_NO,  0,
        _dwarf_gnu_index_head_destructor},

    /* 0x36 54 Used starting May 2020  DW_DLA_RNGLISTS_HEAD */
    {sizeof(struct Dwarf_Rnglists_Head_s),MULTIPLY_NO,  0,
        _dwarf_rnglists_head_destructor},

    /*  now,  we have types that are public. */
    /* 0x37 55.  New in June 2014. Gdb. */
    {sizeof(struct Dwarf_Gdbindex_s),MULTIPLY_NO,  0, 0},

    /* 0x38 56.  New in July 2014. */
    /* DWARF5 DebugFission dwp file sections
        .debug_cu_index and .debug_tu_index . */
    {sizeof(struct Dwarf_Xu_Index_Header_s),MULTIPLY_NO,  0, 0},

    /*  These required by new features in DWARF5. Also usable
        for DWARF2,3,4. */
    /* 0x39 57 DW_DLA_LOC_BLOCK_C DWARF5 */
    {sizeof(struct Dwarf_Loc_Expr_Op_s),MULTIPLY_CT, 0, 0},

    /* 0x3a 58  DW_DLA_LOCDESC_C */
    {sizeof(struct Dwarf_Locdesc_c_s),MULTIPLY_CT,
        _dwarf_locdesc_c_constructor, 0},

    /* 0x3b 59 DW_DLA_LOC_HEAD_C  */
    {sizeof(struct Dwarf_Loc_Head_c_s),MULTIPLY_NO, 0,
        _dwarf_loclists_head_destructor},

    /* 0x3c 60 DW_DLA_MACRO_CONTEXT */
    {sizeof(struct Dwarf_Macro_Context_s),MULTIPLY_NO,
        _dwarf_macro_constructor,0},

    /* 0x3d 61 DW_DLA_CHAIN_2 */
    {sizeof(struct Dwarf_Chain_o),MULTIPLY_NO, 0, 0},

    /* 0x3e 62 DW_DLA_DSC_HEAD */
    {sizeof(struct Dwarf_Dsc_Head_s),MULTIPLY_NO, 0,
        _dwarf_dsc_destructor},

    /* 0x3f 63 DW_DLA_DNAMES_HEAD */
    {sizeof(struct Dwarf_Dnames_Head_s),MULTIPLY_NO, 0,
        _dwarf_dnames_destructor},

    /* 0x40 64 DW_DLA_STR_OFFSETS */
    {sizeof(struct Dwarf_Str_Offsets_Table_s),MULTIPLY_NO, 0,0},

    /* 0x41 65 DW_DLA_DEBUG_ADDR */
    {sizeof(struct Dwarf_Debug_Addr_Table_s),MULTIPLY_NO, 0,0},
};

/*  What precedes each allocation. payload makes a pointer that is
    not one of ours (a string in a section, say) recognizable. */
typedef struct AllocHeader {
    alignas(16) Link link;   /* in the live list */
    void *payload;           /* the allocation; NULL once dealloc'd */
    unsigned short type;     /* DW_DLA_* */
    unsigned char size_class;
} AllocHeader;

/*  Size classes: header and payload rounded up to a power of two,
    64 bytes to 2 GiB. */
enum { CLASS_MIN_SHIFT = 6, CLASS_COUNT = 26 };

struct Dwarf_Alloc_s {
    Arena arena;   /* holds this, the Dwarf_Debug and the pools */
    Pool pools[CLASS_COUNT];
    Link live;
};

/*  A Dwarf_Debug's arena reserves address space only, committing
    as it fills. */
#define DEBUG_ARENA_RESERVE ((size_t)4 << 30)

/*  Errors made with no Dwarf_Debug to hold them, as when an init
    fails: a few slots, free again once dealloc'd. */
enum { NO_DBG_ERRORS = 10 };
static struct {
    bool used;
    struct Dwarf_Error_s error;
} no_dbg_errors[NO_DBG_ERRORS];

struct Dwarf_Error_s *
_dwarf_special_no_dbg_error_malloc(void)
{
    for (int i = 0; i < NO_DBG_ERRORS; ++i) {
        if (!no_dbg_errors[i].used) {
            no_dbg_errors[i].used = true;
            mem_zero(&no_dbg_errors[i].error,
                sizeof no_dbg_errors[i].error);
            no_dbg_errors[i].error.er_static_alloc = DE_MALLOC;
            return &no_dbg_errors[i].error;
        }
    }
    return NULL;
}

static void
release_no_dbg_error(void *space)
{
    for (int i = 0; i < NO_DBG_ERRORS; ++i) {
        if (no_dbg_errors[i].used &&
            space == &no_dbg_errors[i].error) {
            _dwarf_error_destructor(space);
            no_dbg_errors[i].used = false;
            return;
        }
    }
}

/*  This function returns a pointer to a region
    of memory.  For alloc_types that are not
    strings or lists of pointers, only 1 struct
    can be requested at a time.  This is indicated
    by an input count of 1.  For strings, count
    equals the length of the string it will
    contain, i.e it the length of the string
    plus 1 for the terminating null.  For lists
    of pointers, count is equal to the number of
    pointers.  For DW_DLA_FRAME_BLOCK, DW_DLA_RANGES, and
    DW_DLA_LOC_BLOCK allocation types also, count
    is the count of the number of structs needed.

    This function cannot be used to allocate a
    Dwarf_Debug_s struct.  */
char *
_dwarf_get_alloc(Dwarf_Debug dbg,
    Dwarf_Small alloc_type, Dwarf_Unsigned count)
{
    unsigned int type = alloc_type;

    if (IS_INVALID_DBG(dbg) || type >= ALLOC_AREA_INDEX_TABLE_MAX) {
        return NULL;
    }
    Dwarf_Unsigned basesize = alloc_instance_basics[type].ia_struct_size;
    short action = alloc_instance_basics[type].ia_multiply_count;
    Dwarf_Unsigned size = basesize;
    if (action == MULTIPLY_CT) {
        size = basesize * count;
    } else if (action == MULTIPLY_SP) {
        /* DW_DLA_ADDR.. count * largest size */
        size = count *
            (sizeof(Dwarf_Addr) > sizeof(Dwarf_Off) ?
            sizeof(Dwarf_Addr) : sizeof(Dwarf_Off));
    }
    if (count > ((Dwarf_Unsigned)1 << 31) ||
        size > ((Dwarf_Unsigned)1 << (CLASS_MIN_SHIFT +
            CLASS_COUNT - 1)) - sizeof(AllocHeader)) {
        return NULL;
    }
    size_t total = sizeof(AllocHeader) + (size_t)size;
    int c = 0;
    while (((size_t)1 << (CLASS_MIN_SHIFT + c)) < total) {
        ++c;
    }

    struct Dwarf_Alloc_s *al = dbg->de_alloc;
    AllocHeader *h = pool_get(&al->pools[c]);
    if (!h) {
        return NULL;
    }
    char *mem = (char *)(h + 1);
    h->payload = mem;
    h->type = (unsigned short)type;
    h->size_class = (unsigned char)c;
    if (alloc_instance_basics[type].specialconstructor &&
        alloc_instance_basics[type].specialconstructor(dbg, mem) !=
            DW_DLV_OK) {
        h->payload = NULL;
        pool_put(&al->pools[c], h);
        return NULL;
    }
    list_push_back(&al->live, &h->link);
    return mem;
}

/*  The header of space if _dwarf_get_alloc() gave it out and it is
    still live, else NULL. */
static AllocHeader *
live_header(struct Dwarf_Alloc_s *al, void *space)
{
    unsigned char *p = space;
    unsigned char *base = al->arena.base;
    if (p < base + sizeof(AllocHeader) || p >= base + al->arena.used) {
        return NULL;
    }
    AllocHeader *h = (AllocHeader *)space - 1;
    return h->payload == space ? h : NULL;
}

static enum Dwarf_Sec_Alloc_Pref _dwarf_global_load_preference =
    Dwarf_Alloc_Malloc;

/*  If zero passed in this just returns the current
    global preference, setting nothing. Only malloc
    is available here. */
enum Dwarf_Sec_Alloc_Pref
dwarf_set_load_preference(
    enum Dwarf_Sec_Alloc_Pref dw_load_preference)
{
    (void)dw_load_preference;
    return _dwarf_global_load_preference;
}

int
dwarf_get_mmap_count(Dwarf_Debug dbg,
    Dwarf_Unsigned *dw_mmap_count,
    Dwarf_Unsigned *dw_mmap_size,
    Dwarf_Unsigned *dw_malloc_count,
    Dwarf_Unsigned *dw_malloc_size)
{
    unsigned long  total_entries =
        dbg->de_debug_sections_total_entries;
    unsigned  long i = 0;
    Dwarf_Unsigned mma_count = 0;
    Dwarf_Unsigned mma_size = 0;
    Dwarf_Unsigned mal_count = 0;
    Dwarf_Unsigned mal_size = 0;

    for ( ; i < total_entries; ++i) {
        struct Dwarf_Section_s *sec =
            dbg->de_debug_sections[i].ds_secdata;

        if (!sec->dss_size) {
            continue;
        }
        switch(sec->dss_actual_load_type) {
        case  Dwarf_Alloc_Malloc:
            mal_count++;
            mal_size += sec->dss_size;
            break;
        case  Dwarf_Alloc_Mmap:
            mma_count++;
            mma_size += sec->dss_size;
            break;
        case  Dwarf_Alloc_None:
        default:
            break;
        }
    }
    if (dw_mmap_count) {
        *dw_mmap_count = mma_count;
    }
    if (dw_mmap_size) {
        *dw_mmap_size = mma_size;
    }
    if (dw_malloc_count) {
        *dw_malloc_count = mal_count;
    }
    if (dw_malloc_size) {
        *dw_malloc_size = mal_size;
    }
    return DW_DLV_OK;
}

enum Dwarf_Sec_Alloc_Pref
_dwarf_determine_section_allocation_type(void)
{
    return _dwarf_global_load_preference;
}

/*  These wrappers for dwarf_dealloc enable type-checking
    at call points. */
void
dwarf_dealloc_error(Dwarf_Debug dbg, Dwarf_Error err)
{
    dwarf_dealloc(dbg,err,DW_DLA_ERROR);
}
void
dwarf_dealloc_die( Dwarf_Die die)
{
    Dwarf_Debug dbg = 0;
    Dwarf_CU_Context context = 0;

    if (!die) {
        return;
    }
    context = die->di_cu_context;
    if (!context) {
        return;
    }
    dbg = context->cc_dbg;
    if (IS_INVALID_DBG(dbg)) {
        return;
    }
    dwarf_dealloc(dbg,die,DW_DLA_DIE);
}

void
dwarf_dealloc_attribute(Dwarf_Attribute attr)
{
    Dwarf_Debug dbg = 0;

    if (!attr) {
        return;
    }
    dbg = attr->ar_dbg;
    dwarf_dealloc(dbg,attr,DW_DLA_ATTR);
}

/*  Runs the destructor of space, which _dwarf_get_alloc() gave out,
    and makes it reusable. A pointer that is not a live allocation
    of dbg, as a DW_DLA_STRING into a section is, is left alone;
    so is one whose alloc_type is not the one it was made with.
    An error made without a dbg may be dealloc'd with or without
    one. */
void
dwarf_dealloc(Dwarf_Debug dbg,
    Dwarf_Ptr space, Dwarf_Unsigned alloc_type)
{
    if (!space) {
        return;
    }
    if (IS_INVALID_DBG(dbg)) {
        release_no_dbg_error(space);
        return;
    }
    if (alloc_type == DW_DLA_ERROR) {
        Dwarf_Error ep = (Dwarf_Error)space;

        if (ep->er_static_alloc == DE_STATIC) {
            /*  The arena was full, or there was no dbg.
                Nothing to delete; er_errval signals that
                the space was dealloc'd. */
            _dwarf_failsafe_error.er_errval =
                DW_DLE_FAILSAFE_ERRVAL;
            _dwarf_error_destructor(ep);
            return;
        }
        if (ep->er_static_alloc == DE_MALLOC) {
            release_no_dbg_error(space);
            return;
        }
        dbg = dbg->de_errors_dbg;
    }
    struct Dwarf_Alloc_s *al = dbg->de_alloc;
    AllocHeader *h = live_header(al, space);
    if (!h || h->type != alloc_type) {
        return;
    }
    if (alloc_instance_basics[h->type].specialdestructor) {
        alloc_instance_basics[h->type].specialdestructor(space);
    }
    list_remove(&h->link);
    h->payload = NULL;
    pool_put(&al->pools[h->size_class], h);
}

/*  A Dwarf_Debug, zeroed, in an arena of its own. */
Dwarf_Debug
_dwarf_get_debug(void)
{
    Arena a;
    if (arena_init(&a, DEBUG_ARENA_RESERVE) != OK) {
        return NULL;
    }
    /* The first pushes of a fresh arena fit. */
    struct Dwarf_Alloc_s *al = ARENA_NEW(&a, struct Dwarf_Alloc_s, 1);
    al->arena = a;
    for (int c = 0; c < CLASS_COUNT; ++c) {
        pool_init(&al->pools[c], &al->arena,
            (size_t)1 << (CLASS_MIN_SHIFT + c));
    }
    list_init(&al->live);
    Dwarf_Debug dbg = ARENA_NEW(&al->arena, struct Dwarf_Debug_s, 1);
    dbg->de_magic = DBG_IS_VALID;
    dbg->de_alloc = al;
    return dbg;
}

/*  Runs the destructors of what is still live, then releases the
    arena, dbg with it. */
void
_dwarf_free_debug(Dwarf_Debug dbg)
{
    struct Dwarf_Alloc_s *al = dbg->de_alloc;

    dbg->de_in_tdestroy = TRUE;
    while (!list_empty(&al->live)) {
        AllocHeader *h = LIST_ENTRY(al->live.next, AllocHeader, link);
        void *space = h->payload;

        /*  Out of the list first: a destructor may dealloc others,
            but this one no more. */
        list_remove(&h->link);
        h->payload = NULL;
        if (alloc_instance_basics[h->type].specialdestructor) {
            alloc_instance_basics[h->type].specialdestructor(space);
        }
    }
    dbg->de_magic = 0;
    Arena a = al->arena;
    arena_release(&a);
}
