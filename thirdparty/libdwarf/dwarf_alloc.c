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
#include "dwarf_gdbindex.h"
#include "dwarf_xu_index.h"
#include "dwarf_rnglists.h"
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
/*  This translates into de_alloc_hdr into a per-instance size
    and allows room for a constructor/destructor pointer.
    Rearranging the DW_DLA values would break binary compatibility
    so that is not an option.
*/
struct ial_s {
    /*  In bytes, one struct instance.  */
    short ia_struct_size;

    /*  Not a count, but a MULTIPLY{_NO,_CT} value. */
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

/*  The types made here; dwarf_dealloc() leaves the rest alone. */
static const
struct ial_s alloc_instance_basics[ALLOC_AREA_INDEX_TABLE_MAX] = {
    [DW_DLA_STRING] = {1, MULTIPLY_CT, 0, 0},
    [DW_DLA_DIE] = {sizeof(struct Dwarf_Die_s), MULTIPLY_NO, 0, 0},
    [DW_DLA_LINE] = {sizeof(struct Dwarf_Line_s), MULTIPLY_NO, 0, 0},
    [DW_DLA_ATTR] = {sizeof(struct Dwarf_Attribute_s), MULTIPLY_NO, 0, 0},
    [DW_DLA_ERROR] = {sizeof(struct Dwarf_Error_s), MULTIPLY_NO, 0, 0},
    [DW_DLA_LIST] = {sizeof(Dwarf_Ptr), MULTIPLY_CT, 0, 0},
    [DW_DLA_RANGES] = {sizeof(Dwarf_Ranges), MULTIPLY_CT, 0, 0},
    [DW_DLA_CHAIN] = {sizeof(struct Dwarf_Chain_s), MULTIPLY_NO, 0, 0},
    [DW_DLA_CU_CONTEXT] = {sizeof(struct Dwarf_CU_Context_s),
        MULTIPLY_NO, 0, 0},
    [DW_DLA_LINE_CONTEXT] = {sizeof(struct Dwarf_Line_Context_s),
        MULTIPLY_NO, _dwarf_line_context_constructor,
        _dwarf_line_context_destructor},
    [DW_DLA_RNGLISTS_HEAD] = {sizeof(struct Dwarf_Rnglists_Head_s),
        MULTIPLY_NO, 0, _dwarf_rnglists_head_destructor},
    [DW_DLA_XU_INDEX] = {sizeof(struct Dwarf_Xu_Index_Header_s),
        MULTIPLY_NO, 0, 0},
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
    Arena scratch;
};

/*  A Dwarf_Debug's arena reserves address space only, committing
    as it fills. */
#define DEBUG_ARENA_RESERVE ((size_t)4 << 30)
#define SCRATCH_ARENA_RESERVE ((size_t)256 << 20)

/*  Errors made with no Dwarf_Debug to hold them, as when an init
    fails: a few slots, free again once dealloc'd. */
enum { NO_DBG_ERRORS = 10, NO_DBG_MSG = 256 };
static struct {
    bool used;
    struct Dwarf_Error_s error;
    char msg[NO_DBG_MSG];
} no_dbg_errors[NO_DBG_ERRORS];

static void
release_no_dbg_error(void *space)
{
    for (int i = 0; i < NO_DBG_ERRORS; ++i) {
        if (no_dbg_errors[i].used &&
            space == &no_dbg_errors[i].error) {
            no_dbg_errors[i].used = false;
            return;
        }
    }
}

/*  size bytes of zeroed space of type (0 for _dwarf_calloc), its
    constructor run, in the live list; NULL when the arena is full. */
static char *
alloc_space(Dwarf_Debug dbg, unsigned type, Dwarf_Unsigned size)
{
    if (size > ((Dwarf_Unsigned)1 << (CLASS_MIN_SHIFT +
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

/*  This function returns a pointer to a region
    of memory.  For alloc_types that are not
    strings or lists of pointers, only 1 struct
    can be requested at a time.  This is indicated
    by an input count of 1.  For strings, count
    equals the length of the string it will
    contain, i.e it the length of the string
    plus 1 for the terminating null.  For lists
    of pointers, count is equal to the number of
    pointers.  For DW_DLA_RANGES also, count
    is the count of the number of structs needed.

    This function cannot be used to allocate a
    Dwarf_Debug_s struct.  */
char *
_dwarf_get_alloc(Dwarf_Debug dbg,
    Dwarf_Small alloc_type, Dwarf_Unsigned count)
{
    unsigned int type = alloc_type;

    if (IS_INVALID_DBG(dbg) || type >= ALLOC_AREA_INDEX_TABLE_MAX ||
        count > ((Dwarf_Unsigned)1 << 31)) {
        return NULL;
    }
    Dwarf_Unsigned size = alloc_instance_basics[type].ia_struct_size;
    if (alloc_instance_basics[type].ia_multiply_count == MULTIPLY_CT) {
        size *= count;
    }
    return alloc_space(dbg, type, size);
}

void *
_dwarf_calloc(Dwarf_Debug dbg, Dwarf_Unsigned count, size_t size)
{
    if (size && count > (Dwarf_Unsigned)-1 / size) {
        return NULL;
    }
    return alloc_space(dbg, 0, count * size);
}

/*  The header of space if _dwarf_get_alloc() or _dwarf_calloc() gave
    it out and it is still live, else NULL. */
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

/*  Runs the destructor of live space and makes it reusable. */
static void
release_space(struct Dwarf_Alloc_s *al, AllocHeader *h)
{
    if (alloc_instance_basics[h->type].specialdestructor) {
        alloc_instance_basics[h->type].specialdestructor(h->payload);
    }
    list_remove(&h->link);
    h->payload = NULL;
    pool_put(&al->pools[h->size_class], h);
}

void
_dwarf_free(Dwarf_Debug dbg, void *p)
{
    if (!p) {
        return;
    }
    AllocHeader *h = live_header(dbg->de_alloc, p);
    if (h && h->type == 0) {
        release_space(dbg->de_alloc, h);
    }
}

Dwarf_Error
_dwarf_make_error(Dwarf_Debug dbg, Dwarf_Signed errval, const char *msg)
{
    size_t len = 0;
    while (msg && msg[len]) {
        ++len;
    }
    Dwarf_Error e = NULL;
    char *text = NULL;
    if (dbg) {
        if (!IS_INVALID_DBG(dbg)) {
            e = (Dwarf_Error)alloc_space(dbg, DW_DLA_ERROR,
                sizeof(struct Dwarf_Error_s) + (msg ? len + 1 : 0));
        }
        if (e) {
            e->er_static_alloc = DE_STANDARD;
            text = (char *)(e + 1);
        }
    } else {
        for (int i = 0; i < NO_DBG_ERRORS && !e; ++i) {
            if (!no_dbg_errors[i].used) {
                no_dbg_errors[i].used = true;
                e = &no_dbg_errors[i].error;
                mem_zero(e, sizeof *e);
                e->er_static_alloc = DE_MALLOC;
                text = no_dbg_errors[i].msg;
                if (len >= NO_DBG_MSG) {
                    len = NO_DBG_MSG - 1;
                }
            }
        }
    }
    if (!e) {
        e = &_dwarf_failsafe_error;
        e->er_static_alloc = DE_STATIC;
        e->er_errval = errval;
        return e;
    }
    e->er_errval = errval;
    if (msg) {
        mem_copy(text, msg, len);
        text[len] = 0;
        e->er_msg = text;
    }
    return e;
}

Dwarf_Scratch
_dwarf_scratch_begin(Dwarf_Debug dbg)
{
    Dwarf_Scratch s = { dbg, 0 };
    if (!IS_INVALID_DBG(dbg)) {
        s.sc_mark = arena_mark(&dbg->de_alloc->scratch);
    }
    return s;
}

void
_dwarf_scratch_end(Dwarf_Scratch *s)
{
    if (!IS_INVALID_DBG(s->sc_dbg)) {
        arena_reset(&s->sc_dbg->de_alloc->scratch, s->sc_mark);
    }
}

void *
_dwarf_scratch_alloc(Dwarf_Scratch *s, Dwarf_Unsigned count, size_t size)
{
    if (IS_INVALID_DBG(s->sc_dbg) ||
        (size && count > (size_t)-1 / size)) {
        return NULL;
    }
    return arena_push(&s->sc_dbg->de_alloc->scratch,
        (size_t)count * size, 16);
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
            return;
        }
        if (ep->er_static_alloc == DE_MALLOC) {
            release_no_dbg_error(space);
            return;
        }
    }
    AllocHeader *h = live_header(dbg->de_alloc, space);
    if (h && h->type == alloc_type) {
        release_space(dbg->de_alloc, h);
    }
}

/*  A Dwarf_Debug, zeroed, in an arena of its own. */
Dwarf_Debug
_dwarf_get_debug(void)
{
    Arena a;
    if (arena_init(&a, DEBUG_ARENA_RESERVE) != OK) {
        return NULL;
    }
    Arena scratch;
    if (arena_init(&scratch, SCRATCH_ARENA_RESERVE) != OK) {
        arena_release(&a);
        return NULL;
    }
    /* The first pushes of a fresh arena fit. */
    struct Dwarf_Alloc_s *al = ARENA_NEW(&a, struct Dwarf_Alloc_s, 1);
    al->arena = a;
    al->scratch = scratch;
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
    arena_release(&al->scratch);
    Arena a = al->arena;
    arena_release(&a);
}
