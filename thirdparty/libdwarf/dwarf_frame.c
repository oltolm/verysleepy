/*
  Copyright (C) 2000-2006 Silicon Graphics, Inc.  All Rights Reserved.
  Portions Copyright (C) 2007-2025 David Anderson. All Rights Reserved.
  Portions Copyright 2012 SN Systems Ltd. All rights reserved.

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

#include <config.h>

#include <stdlib.h> /* calloc() free() */
#include <string.h> /* memset() */
#include <stdio.h> /* memset() */
#include <limits.h> /* MAX/MIN() */

#if defined(_WIN32) && defined(HAVE_STDAFX_H)
#include "stdafx.h"
#endif /* HAVE_STDAFX_H */

#ifdef HAVE_STDINT_H
#include <stdint.h> /* uintptr_t */
#endif /* HAVE_STDINT_H */

#include "dwarf.h"
#include "libdwarf.h"
#include "dwarf_local_malloc.h"
#include "libdwarf_private.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"
#include "dwarf_alloc.h"
#include "dwarf_error.h"
#include "dwarf_util.h"
#include "dwarf_frame.h"
#include "dwarf_arange.h" /* Using Arange as a way to build a list */
#include "dwarf_string.h"
#include "dwarf_safe_arithmetic.h"

static const struct Dwarf_Frame_s zero_frame;

/*  Any frame table, not just fde frame table */
void
_dwarf_empty_frame_table(struct Dwarf_Frame_s *frame)
{
    Dwarf_Regtable3 * rt = 0;

    if (!frame) {
        return; /* impossible */
    }
    if (frame->fr_owns_regtable) {
        rt = frame->fr_regtable;
        if (rt) {
            free(rt->rt3_rules);
            rt->rt3_rules = 0;
            rt->rt3_reg_table_size = 0;
            free(rt);
        }
        frame->fr_regtable = 0;
        frame->fr_owns_regtable = FALSE;
    }
}

/*  Return DW_DLV_OK if we succeed. else return DW_DLV_ERROR.  */
int
_dwarf_frame_constructor(Dwarf_Debug dbg, void *frame)
{
    (void)frame;
    if (IS_INVALID_DBG(dbg)) {
        return DW_DLV_ERROR;
    }
    return DW_DLV_OK;
}

void
_dwarf_frame_destructor(void *frame)
{
    struct Dwarf_Frame_s *fp = frame;
    _dwarf_empty_frame_table(fp);
}
void
_dwarf_cie_destructor(void *c)
{
    Dwarf_Cie cie = (Dwarf_Cie)c;

    if (cie->ci_initial_table) {
        Dwarf_Frame f = cie->ci_initial_table;
        dwarf_dealloc(cie->ci_dbg,f,DW_DLA_FRAME);
        cie->ci_initial_table = 0;
    }
}

void
_dwarf_fde_destructor(void *f)
{
    struct Dwarf_Fde_s *fde = f;

    if (fde->fd_fde_owns_cie) {
        Dwarf_Debug dbg = fde->fd_dbg;

        if (!dbg->de_in_tdestroy) {
            /*  This is just for dwarf_get_fde_for_die() and
                must not be applied in alloc tree destruction. */
            dwarf_dealloc(fde->fd_dbg,fde->fd_cie,DW_DLA_CIE);
            fde->fd_cie = 0;
        }
    }
    if (fde->fd_have_fde_frame_tab) {
        _dwarf_empty_frame_table(&fde->fd_fde_frame_table);
        fde->fd_have_fde_frame_tab = FALSE;
        fde->fd_fde_frame_table = zero_frame;
    }
}
void
_dwarf_frame_instr_destructor(void *f)
{
    Dwarf_Frame_Instr_Head head = f;
    Dwarf_Debug dbg = head->fh_dbg;
    Dwarf_Unsigned count = head->fh_array_count;
    Dwarf_Unsigned i = 0;

    for ( ; i < count ; ++i) {
        free(head->fh_array[i]);
        head->fh_array[i] = 0;
    }
    dwarf_dealloc(dbg,head->fh_array,DW_DLA_LIST);
    head->fh_array = 0;
    head->fh_array_count = 0;
}
