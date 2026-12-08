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

/*  count zeroed objects of size bytes in arena; NULL when it is
    full, or NULL itself (a scratch that did not begin). Nothing
    frees them: the arena's owner gives them back at once. A
    Dwarf_Debug's own go to dbg->de_arena. */
static inline void *
_dwarf_arena_calloc(Arena *arena, Dwarf_Unsigned count, size_t size)
{
    if (!arena || (size && count > (size_t)-1 / size)) {
        return NULL;
    }
    return arena_push(arena, (size_t)count * size, 16);
}

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* DWARF_ALLOC_H */
