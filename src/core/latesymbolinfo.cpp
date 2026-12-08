/*=====================================================================
latesymbolinfo.cpp
--------------
Copyright (C) Vladimir Panteleev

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

#include "latesymbolinfo.h"
#include <Dbgeng.h>
#include <dbghelp.h>
#include <comdef.h>
#include <sstream>
#include <wrl/client.h>
#include "../utils/except.h"
#include "latesymbolinfo.h"
#include "../profiler/prefs.h"
#include "../utils/log.h"

#ifndef _MSC_VER
#define __in
#define __out
#endif

using Microsoft::WRL::ComPtr;

void comenforce(HRESULT result, const char *where = NULL)
{
	if (result == S_OK)
		return;

	std::wostringstream message;
	if (where)
		message << where;

	_com_error error(result);
	message << ": " << error.ErrorMessage();
	message << " (error " << result << ")";

	throw SleepyException(message.str());
}


LateSymbolInfo::LateSymbolInfo()
	:	debugClient5(NULL), debugControl4(NULL), debugSymbols3(NULL)
{
}

LateSymbolInfo::~LateSymbolInfo()
{
	unloadMinidump();
}

// Send debugger output to the core log.
// The UI implements a logging facility in the form of a log panel.
struct DebugOutputCallbacksWide : public IDebugOutputCallbacksWide
{
	HRESULT STDMETHODCALLTYPE QueryInterface(__in REFIID /*InterfaceId*/,
											 __out PVOID * /*Interface*/) noexcept override
	{
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() noexcept override { return 1; }
	ULONG STDMETHODCALLTYPE Release() noexcept override { return 0; }

	HRESULT STDMETHODCALLTYPE Output(__in ULONG /*Mask*/, __in PCWSTR Text) noexcept override
	{
		//OutputDebugStringW(Text);
		core_log(CORE_LOG_INFO, L"%ls", Text);
		return S_OK;
	}
};

static DebugOutputCallbacksWide *debugOutputCallbacksWide = new DebugOutputCallbacksWide();

void LateSymbolInfo::loadMinidump(const std::wstring& dumppath, bool delete_when_done)
{
	// Method credit to http://stackoverflow.com/a/8119364/21501

	if (debugClient5 || debugControl4 || debugSymbols3)
	{
		// maybe the user moved a .pdb to somewhere where we can now find it?
		unloadMinidump();
	}

	ComPtr<IDebugClient> debugClient;

	SetLastError(0);
	comenforce(DebugCreate(IID_PPV_ARGS(&debugClient)), "DebugCreate");
	comenforce(debugClient.As(&debugClient5), "QueryInterface(IDebugClient5)");
	comenforce(debugClient.As(&debugControl4), "QueryInterface(IDebugControl4)");
	comenforce(debugClient.As(&debugSymbols3), "QueryInterface(IDebugSymbols3)");
	comenforce(debugClient5->SetOutputCallbacksWide(debugOutputCallbacksWide), "IDebugClient5::SetOutputCallbacksWide");
	comenforce(debugSymbols3->SetSymbolOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_OMAP_FIND_NEAREST | SYMOPT_AUTO_PUBLICS | SYMOPT_DEBUG), "IDebugSymbols::SetSymbolOptions");

	std::wstring sympath;
	prefs.AdjustSymbolPath(sympath, true);

	comenforce(debugSymbols3->SetSymbolPathWide(sympath.c_str()), "IDebugSymbols::SetSymbolPathWide");
	comenforce(debugClient5->OpenDumpFileWide(dumppath.c_str(), 0), "IDebugClient5::OpenDumpFileWide");
	comenforce(debugControl4->WaitForEvent(0, INFINITE), "IDebugControl::WaitForEvent");

	// Since we can't just enumerate all symbols in all modules referenced by the minidump,
	// we have to keep the debugger session open and query symbols as requested by the
	// profiler GUI.

	// If we are given a temporary file, clean it up later
	if (delete_when_done)
		file_to_delete = dumppath;
}

void LateSymbolInfo::unloadMinidump()
{
	if (debugClient5)
	{
		debugClient5->EndSession(DEBUG_END_ACTIVE_TERMINATE);
		debugClient5 = nullptr;
	}
	if (debugControl4)
	{
		debugControl4 = nullptr;
	}
	if (debugSymbols3)
	{
		debugSymbols3 = nullptr;
	}

	if (!file_to_delete.empty())
	{
		DeleteFileW(file_to_delete.c_str());
		file_to_delete.clear();
	}
}

wchar_t LateSymbolInfo::buffer[4096];

void LateSymbolInfo::filterSymbol(Database::Address address, std::wstring &module, std::wstring &procname, std::wstring &sourcefile, unsigned &sourceline)
{
	if (debugSymbols3)
	{
		ULONG moduleindex;
		if (SUCCEEDED(debugSymbols3->GetModuleByOffset(address, 0, &moduleindex, NULL)))
			if (SUCCEEDED(debugSymbols3->GetModuleNameStringWide(DEBUG_MODNAME_MODULE, moduleindex, 0, buffer, _countof(buffer), NULL)))
				module = buffer;

		if (SUCCEEDED(debugSymbols3->GetNameByOffsetWide(address, buffer, _countof(buffer), NULL, NULL)))
		{
			std::wstring name = buffer;
			if (module != name)
			{
				procname = name;

				// Remove redundant "Module!" prefix
				size_t modlength = module.length();
				if (procname.length() > modlength+1 && module.compare(0, modlength, procname, 0, modlength)==0 && procname[modlength] == '!')
					procname.erase(0, modlength+1);
			}
		}

		ULONG line;
		if (SUCCEEDED(debugSymbols3->GetLineByOffsetWide(address, &line, buffer, _countof(buffer), NULL, NULL)))
		{
			sourcefile = buffer;
			sourceline = line;
		}
	}
}
