/*=====================================================================
processlist.cpp
---------------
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
#include "processlist.h"
#include "profilergui.h"
#include "persistentlistctrl.h"
#include "threadlist.h"
#include "../profiler/symbolinfo.h"
#include <algorithm>
#include <memory>
#include <wx/msgdlg.h>
#include <wx/progdlg.h>
#include "../utils/except.h"

BEGIN_EVENT_TABLE(ProcessList, wxListCtrl)
EVT_LIST_ITEM_SELECTED(PROCESS_LIST, ProcessList::OnSelected)
EVT_LIST_COL_CLICK(wxID_ANY, ProcessList::OnSort)
EVT_TIMER(PROCESS_LIST_TIMER, ProcessList::OnTimer)
END_EVENT_TABLE()

ProcessList::ProcessList(wxWindow *parent, ThreadList *threadList_)
	: wxListView(parent, PROCESS_LIST, wxDefaultPosition, wxDefaultSize,
				 wxLC_REPORT | wxLC_SINGLE_SEL),
	  timer(this, PROCESS_LIST_TIMER)
{
	if (sleepy_picker_new(&picker) != SLEEPY_OK)
		throw SleepyException(wstr(sleepy_last_error()));
	threadList = threadList_;
	firstUpdate = true;
	selected_process_id = 0;

	syminfo = std::make_unique<SymbolInfo>();

	wxListItem itemCol;
	itemCol.SetText(_T("Process"));
	InsertColumn(COL_NAME, itemCol);
	itemCol.SetText(_T("Type"));
	InsertColumn(COL_TYPE, itemCol);
	itemCol.SetText(_T("CPU"));
	InsertColumn(COL_CPUUSAGE, itemCol);
	itemCol.SetText(_T("Total CPU"));
	InsertColumn(COL_TOTALCPU, itemCol);
	itemCol.SetText(_T("PID"));
	InsertColumn(COL_PID, itemCol);

	SetColumnWidth(COL_NAME, FromDIP(270));
	SetColumnWidth(COL_TYPE, FromDIP(45));
	SetColumnWidth(COL_CPUUSAGE, FromDIP(50));
	SetColumnWidth(COL_TOTALCPU, FromDIP(70));
	SetColumnWidth(COL_PID, FromDIP(50));

	RegisterListCtrlPersistence(this, "ProcessPickerList");
	ShowSortIndicator(COL_CPUUSAGE, false);

	timer.Start(1000); // 1 second interval
}

ProcessList::~ProcessList()
{
	sleepy_picker_free(picker);
}

// The symbol engine's messages go to the log; the dialog only shows that it is working.
static bool downloadProgress(void *ctx, SleepyStr, int done, int)
{
	if (done >= 0 && ctx)
		static_cast<wxProgressDialog *>(ctx)->Pulse();
	return true;
}

void ProcessList::reloadSymbols(bool download, wxProgressDialog *progress)
{
	// Drop the thread list's reference before the old SymbolInfo goes away. Loading
	// symbols pumps the message loop through the progress dialog, so the thread list
	// update can fire partway through and sample the target with this pointer.
	threadList->updateThreads(NULL, 0, NULL);

	syminfo.reset();

	//------------------------------------------------------------------------
	//load up the debug info for it
	//------------------------------------------------------------------------
	try
	{
		unsigned pid = getSelectedProcessId();
		if (!pid)
			throw SleepyException(L"No process selected");

		wxBusyCursor busy;
		// The download fills the symbol cache, which the load below then finds.
		if (download && sleepy_download_symbols(pid, downloadProgress, progress) != SLEEPY_OK)
			throw SleepyException(wstr(sleepy_last_error()));
		syminfo = std::make_unique<SymbolInfo>();
		syminfo->loadSymbols(pid, false);
	}
	catch (SleepyException &e)
	{
		wxMessageBox(L"Error: " + e.wwhat(), L"Profiler Error");
		syminfo = nullptr;
	}

	updateThreadList();
}

void ProcessList::OnSelected(wxListEvent& event)
{
	auto *process = (SleepyProcess *)GetItemData(event.GetIndex());
	unsigned process_id = process ? process->pid : 0;
	if (this->selected_process_id != process_id)
	{
		this->selected_process_id = process_id;
		if (sleepy_picker_select(picker, process_id) != SLEEPY_OK)
			wxLogError("%ls\n", sleepy_last_error().chars);

		// Also refreshes the thread list.
		reloadSymbols(false);
	}
}

unsigned ProcessList::getSelectedProcessId()
{
	auto process = getSelectedProcess();
	return process == nullptr ? 0 : process->pid;
}

const SleepyProcess *ProcessList::getSelectedProcess()
{
	if (GetFirstSelected() != wxNOT_FOUND)
	{
		return (SleepyProcess *)GetItemData(GetFirstSelected());
	}
	else
		return NULL;
}

void ProcessList::updateThreadList()
{
	if (syminfo && getSelectedProcess())
	{
		threadList->updateThreads(picker, getSelectedProcess()->pid, syminfo.get());
	} else {
		threadList->updateThreads(NULL, 0, NULL);
	}
}

void ProcessList::OnTimer(wxTimerEvent& WXUNUSED(event))
{
	GUITHREADINFO guiInfo{};
	guiInfo.cbSize = sizeof(guiInfo);
	if (GetGUIThreadInfo(GetCurrentThreadId(), &guiInfo) &&
		(guiInfo.flags & GUI_INMENUMODE))
		return;

	if (firstUpdate)
	{
		firstUpdate = false;

		updateProcesses();
	}

	updateTimes();

	fillList();

	threadList->refresh();
}

static int ProcessComparator(wxIntPtr item1, wxIntPtr item2, wxIntPtr data)
{
	auto sort_column = ((wxListView *)data)->GetSortIndicator();
	bool ascending = ((wxListView *)data)->IsAscendingSortIndicator();
	auto a = (SleepyProcess *)item1;
	auto b = (SleepyProcess *)item2;
	if (!ascending)
		std::swap(a, b);

	switch (sort_column)
	{
	case ProcessList::COL_NAME:
		return _wcsicmp(a->name.chars, b->name.chars);
	case ProcessList::COL_TYPE: {
		if (a->is_64bit == b->is_64bit)
			return a->cpu_percent < b->cpu_percent ? -1 : a->cpu_percent > b->cpu_percent ? 1 : 0;
		return a->is_64bit < b->is_64bit   ? -1
			   : a->is_64bit > b->is_64bit ? 1
										   : 0;
	}
	case ProcessList::COL_CPUUSAGE:
		return a->cpu_percent < b->cpu_percent ? -1 : a->cpu_percent > b->cpu_percent ? 1 : 0;
	case ProcessList::COL_TOTALCPU:
		return a->cpu_total_ms < b->cpu_total_ms   ? -1
			   : a->cpu_total_ms > b->cpu_total_ms ? 1
												   : 0;
	case ProcessList::COL_PID:
		return a->pid < b->pid ? -1 : a->pid > b->pid ? 1 : 0;
	case ProcessList::NUM_COLUMNS:
		break;
	}
	return 0;
}

void ProcessList::OnSort(wxListEvent& event)
{
	bool ascending;
	if (GetSortIndicator() == event.GetColumn())
	{
		// toggle if we clicked on the same column as last time
		ascending = GetUpdatedAscendingSortIndicator(event.GetColumn());
	} else {
		// if switching columns, start with the default sort for that column type
		ascending = event.GetColumn() < 1 || event.GetColumn() > 4;
	}

	ShowSortIndicator(event.GetColumn(), ascending);
	SortItems(ProcessComparator, (wxIntPtr)this);
}

void ProcessList::fillList()
{
	Freeze();
	for (int i = 0; i < GetItemCount(); ++i)
	{
		SleepyProcess *process = (SleepyProcess *)GetItemData(i);

		this->SetItem(i, COL_NAME, wstr(process->name));

		wxString str;
		if (process->cpu_percent >= 0)
			str = wxString::Format("%i%%", process->cpu_percent);
		else
			str = "-";
		this->SetItem(i, COL_CPUUSAGE, str);

		if (process->cpu_total_ms >= 0)
			str = wxString::Format("%0.1f s", (double)(process->cpu_total_ms) / 1000);
		else
			str = "-";
		this->SetItem(i, COL_TOTALCPU, str);

		str = wxString::Format("%u", process->pid);
		this->SetItem(i, COL_PID, str);
		if (process->is_64bit)
		{
			SetItem(i,COL_TYPE,"64-bit");
		}
		else
		{
			SetItem(i,COL_TYPE,"32-bit");
		}
	}
	Thaw();
}

void ProcessList::updateProcesses()
{
	const SleepyProcess *selectedProcess = this->getSelectedProcess();
	DeleteAllItems();

	processes.clear();
	threadList->updateThreads(NULL, 0, NULL);

	// The thread list is now empty, so re-selecting the same process must
	// repopulate it rather than be skipped as an unchanged selection.
	selected_process_id = 0;
	(void)sleepy_picker_select(picker, 0);

	SleepyProcesses list;
	if (sleepy_picker_refresh(picker) != SLEEPY_OK || sleepy_picker_processes(picker, &list) != SLEEPY_OK)
	{
		wxLogError("%ls\n", sleepy_last_error().chars);
		return;
	}
	this->processes.assign(list.items, list.items + list.count);
	for(int i=0; i<(int)processes.size(); ++i)
	{
		this->InsertItem(i, "");
		SetItemPtrData(i, (wxUIntPtr)&processes[i]);
	}

	// We need to wait a bit before we can get any useful CPU usage data to sort on.
	Sleep(200);
	updateTimes();

	fillList();
	SortItems(ProcessComparator, (wxIntPtr)this);

	// Select the selected process last time the program was run..
	if (!selectedProcess)
	{
		wxString prevProcess;
		config.Read("PrevProcess", &prevProcess, "");
		if (!prevProcess.IsEmpty())
		{
			for (int i = 0; i < GetItemCount(); ++i)
			{
				auto *process = (SleepyProcess *)GetItemData(i);
				if (wstr(process->name) == prevProcess)
				{
					this->SetFocus();
					this->EnsureVisible(i);
					this->Select(i);
					break;
				}
			}
		}
	}
}

void ProcessList::updateTimes()
{
	SleepyProcesses list;
	if (sleepy_picker_update(picker) != SLEEPY_OK || sleepy_picker_processes(picker, &list) != SLEEPY_OK)
	{
		wxLogError("%ls\n", sleepy_last_error().chars);
		return;
	}

	// The rows keep their places; only the times change.
	for (int i = 0; i < list.count && i < (int)processes.size(); ++i)
	{
		processes[i].cpu_percent = list.items[i].cpu_percent;
		processes[i].cpu_total_ms = list.items[i].cpu_total_ms;
	}
}
