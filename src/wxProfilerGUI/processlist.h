/*=====================================================================
processlist.h
-------------
File created by ClassTemplate on Sun Mar 20 17:33:43 2005

Copyright (C) Nicholas Chapman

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
#pragma once

#include "../core/sleepyapi.h"
#include <memory>
#include <vector>
#include <wx/listctrl.h>
#include <wx/timer.h>

// DE: 20090325 ProcessList knows about threadlist and updates it based on process selection
class ThreadList;
class SymbolInfo;
class wxProgressDialog;
class wxTimerEvent;

/*=====================================================================
ProcessList
-----------

=====================================================================*/
class ProcessList : public wxListView
{
public:
	/*=====================================================================
	ProcessList
	-----------

	=====================================================================*/
	// DE: 20090325 ProcessList knows about threadlist and updates it based on process selection
	ProcessList(wxWindow *parent, ThreadList *threadList);
	~ProcessList();

	void OnSelected(wxListEvent& event);
	void OnTimer(wxTimerEvent& event);
	void OnSort(wxListEvent& event);

	void updateProcesses();
	void updateTimes();
	void updateThreadList();
	void reloadSymbols(bool download, wxProgressDialog *progress = NULL);

	unsigned getSelectedProcessId();

	enum {
		COL_NAME,
		COL_TYPE,
		COL_CPUUSAGE,
		COL_TOTALCPU,
		COL_PID,
		NUM_COLUMNS
	};

private:
	const SleepyProcess *getSelectedProcess();
	SleepyPicker *picker;
	std::vector<SleepyProcess> processes; // the picker's rows, valid until the next refresh
	// DE: 20090325 ProcessList knows about threadlist and updates it based on process selection
	ThreadList* threadList;
	// For the thread list's locations, which sample the target through dbghelp.
	std::unique_ptr<SymbolInfo> syminfo;

	/// Process the thread list was last populated for, so we don't reload its
	/// symbols again. Keyed by PID rather than row, as rows are rebuilt by
	/// updateProcesses() and reordered by sorting.
	unsigned selected_process_id;
	wxTimer timer;
	bool firstUpdate;

	void fillList();

	DECLARE_EVENT_TABLE()
};


enum
{
	PROCESS_LIST = 4000,
	PROCESS_LIST_TIMER = 4001
};
