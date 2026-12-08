/*

  Copyright (C) 2000-2005 Silicon Graphics, Inc. All Rights Reserved.
  Portions Copyright (C) 2008-2020 David Anderson.  All Rights Reserved.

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

#include <stdio.h>  /* stderr fflush() fprintf() */
#include <string.h> /* memcpy() strcmp() strlen() */


#include "dwarf.h"
#include "libdwarf.h"
#include "dwarf_local_malloc.h"
#include "libdwarf_private.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"
#include "dwarf_util.h"
#include "dwarf_alloc.h"
#include "dwarf_string.h"
#include "dwarf_error.h"

#undef DEBUG

/* Array to hold string representation of errors. Any time a
   define is added to the list in libdwarf.h, a string should be
   added to this Array
*/
#include "dwarf_errmsg_list.h"

/*  This function performs error handling as described in the
    libdwarf consumer document section 3.  Dbg is the Dwarf_debug
    structure being processed.  Error is a pointer to the pointer
    to the error descriptor that will be returned.  Errval is an
    error code listed in dwarf_error.h.

    If the call provides no way to handle the error
    the function simply returns, whereas it used
    (before July 2021) to abort in that case.
*/

/*  The error of each errval with no message, for when there is no
    dbg or it holds all it may. */
static struct Dwarf_Error_s errors_by_number[DW_DLE_LAST + 1];

/*  An error with errval and msg (may be NULL), never freed, so a
    dbg holds a bounded number: it interns the first DE_ERRORS_MAX
    distinct ones, and one that recurs is the same error. Past
    those, or with no dbg, it is the shared one for errval, without
    its message. */
static Dwarf_Error
make_error(Dwarf_Debug dbg, Dwarf_Signed errval, const char *msg)
{
    if (!IS_INVALID_DBG(dbg)) {
        int i = 0;
        for (i = 0; i < dbg->de_error_count; ++i) {
            Dwarf_Error e = dbg->de_errors[i];
            if (e->er_errval == errval && (e->er_msg && msg ?
                !strcmp(e->er_msg, msg) : e->er_msg == msg)) {
                return e;
            }
        }
        if (dbg->de_error_count < DE_ERRORS_MAX) {
            size_t len = msg ? strlen(msg) + 1 : 0;
            Dwarf_Error e = _dwarf_arena_calloc(&dbg->de_arena, 1,
                sizeof(struct Dwarf_Error_s) + len);
            if (e) {
                e->er_errval = errval;
                if (msg) {
                    e->er_msg = (char *)(e + 1);
                    memcpy(e->er_msg, msg, len);
                }
                dbg->de_errors[dbg->de_error_count++] = e;
                return e;
            }
        }
    }
    errors_by_number[errval].er_errval = errval;
    return &errors_by_number[errval];
}

void
_dwarf_error(Dwarf_Debug dbg, Dwarf_Error * error,
    Dwarf_Signed errval)
{
    _dwarf_error_string(dbg,error,errval,0);
}

void
_dwarf_error_string(Dwarf_Debug dbg, Dwarf_Error * error,
    Dwarf_Signed errval,char *msg)
{
    /*  Allow NULL dbg on entry, since sometimes that
        can happen and we want to report the upper-level
        error, not the null dbg error. */
    if (error) {
        *error = make_error(dbg, errval, msg);
        return;
    }
    if (dbg  && dbg->de_errhand != NULL) {
        dbg->de_errhand(make_error(dbg, errval, msg),
            dbg->de_errarg);
        return;
    }
    fflush(stderr);
    fprintf(stderr,
        "\nlibdwarf is unable to record error %s "
        "No error argument or handler available\n",
        dwarf_errmsg_by_number(errval));
    fflush(stderr);
    return;
}

Dwarf_Unsigned
dwarf_errno(Dwarf_Error error)
{
    if (!error) {
        return (0);
    }
    return (error->er_errval);
}

char*
dwarf_errmsg_by_number(Dwarf_Unsigned errornum )
{
    if (errornum > DW_DLE_LAST) {
        return "Dwarf_Error value out of range";
    }
    return ((char *) &_dwarf_errmsgs[errornum][0]);
}

/*
*/
char *
dwarf_errmsg(Dwarf_Error error)
{
    if (!error) {
        return "Dwarf_Error is NULL";
    }
    if (error->er_msg) {
        return error->er_msg;
    }
    return  dwarf_errmsg_by_number(error->er_errval);
}
