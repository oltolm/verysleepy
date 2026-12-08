/*
   Copyright (C) 2000,2005 Silicon Graphics, Inc.  All Rights Reserved.
   Portions Copyright (C) 2008-2023  David Anderson. All Rights Reserved.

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
   Public License along with this program; if not, write
   the Free Software Foundation, Inc., 51 Franklin Street -
   Fifth Floor, Boston MA 02110-1301, USA.
*/

#ifndef DWARF_ALLOC_H
#define DWARF_ALLOC_H

#include "arena.h"

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

char * _dwarf_get_alloc(Dwarf_Debug, Dwarf_Small, Dwarf_Unsigned);
/*  count zeroed objects of size bytes in the Dwarf_Debug's arena,
    NULL when it is full; _dwarf_free() or dwarf_finish() gives
    them back. */
void * _dwarf_calloc(Dwarf_Debug, Dwarf_Unsigned count, size_t size);
void _dwarf_free(Dwarf_Debug, void *);

/*  count zeroed objects of size bytes in arena, which the caller
    keeps; NULL when it is full, or NULL itself (a scratch that did
    not begin). */
void * _dwarf_arena_calloc(Arena *arena, Dwarf_Unsigned count,
    size_t size);

Dwarf_Debug _dwarf_get_debug(void);
void _dwarf_free_debug(Dwarf_Debug);
/*  An error with errval and a copy of msg (may be NULL): in dbg's
    pools, in one of a few slots when dbg is NULL (the message cut
    at 255 bytes), or the failsafe error when there is no room. */
Dwarf_Error _dwarf_make_error(Dwarf_Debug dbg, Dwarf_Signed errval,
    const char *msg);

/*  ALLOC_AREA_INDEX_TABLE_MAX is the size of the
    struct ial_s index_into_allocated array in dwarf_alloc.c
*/
#define ALLOC_AREA_INDEX_TABLE_MAX 66

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* DWARF_ALLOC_H */
