/*=====================================================================
dbginterface.cpp
------------

Copyright (C) Richard Mitton

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

http://www.gnu.org/copyleft/gpl.html
=====================================================================*/
#include "dbginterface.h"
#include <wx/log.h>

DbgHelp dbgHelpDrMingw;
DbgHelp dbgHelpWine;
DbgHelp dbgHelpWineWow64;

#define IMPORT(name) *(void **)&dest->name = (void*)GetProcAddress(hMod, #name)

static bool dbgHelpTryLoad(LPCWSTR name, DbgHelp* dest)
{
	dest->Name = name;
	HMODULE hMod = LoadLibrary(name);
	if (!hMod)
		return false;
	IMPORT(StackWalk64);
	IMPORT(SymFunctionTableAccess64);
	IMPORT(SymGetModuleBase64);
	IMPORT(SymCleanup);
	IMPORT(SymEnumerateModulesW64);
	IMPORT(SymSetSearchPathW);
	IMPORT(SymInitializeW);
	IMPORT(SymSetOptions);
	IMPORT(SymGetOptions);
	IMPORT(SymGetModuleInfoW64);
	IMPORT(SymFromAddrW);
	IMPORT(SymGetLineFromAddrW64);
	IMPORT(SymRegisterCallbackW64);
	IMPORT(SymRefreshModuleList);
	IMPORT(SymSetDbgPrint); // Custom Wine extension
	IMPORT(MiniDumpWriteDump);
	dest->Loaded = true;
	return true;
}

static void dbgHelpLoad(LPCWSTR name, DbgHelp* dest, const wxString& description)
{
	if (!dbgHelpTryLoad(name, dest))
		wxLogWarning("Could not load %s: %s\n%s will be unavailable.", name, wxSysErrorMsg(),
					 description);
}

bool dbgHelpInit(bool useWine)
{
	// Called again when Wine is chosen after startup; what is loaded stays loaded.
	// Import the DrMingw dbghelp.dll
	if (!dbgHelpDrMingw.Loaded)
		dbgHelpLoad(L"dbghelpdr.dll", &dbgHelpDrMingw, "Dr. MinGW debug information");

	// The Wine builds are only shipped when running under Wine, so do not go looking
	// for them otherwise: the load always fails and only produces warnings.
	if (useWine)
	{
		// Import the Wine dbghelp.dll
		if (!dbgHelpWine.Loaded)
			dbgHelpLoad(L"dbghelpw.dll", &dbgHelpWine, "Wine debug information");

		// Import the Wine Wow64 dbghelp.dll
		if (!dbgHelpWineWow64.Loaded)
			dbgHelpLoad(L"dbghelpw_wow64.dll", &dbgHelpWineWow64, "WoW64 Wine debug information");
	}

	return true;
}
