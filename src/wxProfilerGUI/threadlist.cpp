/*=====================================================================
threadList.cpp
---------------
File created by ClassTemplate on Sun Mar 20 17:33:43 2005

Copyright (C) Dan Engelbrecht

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
#include "threadlist.h"
#include "persistentlistctrl.h"
#include "profilergui.h"
#include "../profiler/profiler.h"
#include "../profiler/symbolinfo.h"
#include "../profiler/threadinfo.h"
#include <algorithm>
#include <wx/button.h>
#include <wx/log.h>

#define MAX_NUM_THREAD_LOCATIONS 100 // getting location of thread is very expensive, so only show it for the first X threads in the list
#define MAX_NUM_DISPLAYED_THREADS 1000 // creating very large tables is expensive, limit number of threads to first X in selected sort order

BEGIN_EVENT_TABLE(ThreadList, wxListCtrl)
EVT_LIST_ITEM_SELECTED(THREADS_LIST, ThreadList::OnSelected)
EVT_LIST_ITEM_DESELECTED(THREADS_LIST, ThreadList::OnDeSelected)
EVT_LIST_COL_CLICK(wxID_ANY, ThreadList::OnSort)
END_EVENT_TABLE()

ThreadList::ThreadList(wxWindow *parent, wxButton *_ok_button, wxButton *_all_button)
	: wxListView(parent, THREADS_LIST),
	  ok_button(_ok_button),
	  all_button(_all_button)
{
	wxListItem itemCol;
	itemCol.SetText(_T("Location"));
	InsertColumn(COL_LOCATION, itemCol);
	itemCol.SetText(_T("CPU"));
	InsertColumn(COL_CPUUSAGE, itemCol);
	itemCol.SetText(_T("Total CPU"));
	InsertColumn(COL_TOTALCPU, itemCol);
	itemCol.SetText(_T("TID"));
	InsertColumn(COL_ID, itemCol);
	itemCol.SetText(_T("Thread Name"));
	InsertColumn(COL_NAME, itemCol);

	SetColumnWidth(COL_LOCATION, FromDIP(270));
	SetColumnWidth(COL_CPUUSAGE, FromDIP(50));
	SetColumnWidth(COL_TOTALCPU, FromDIP(70));
	SetColumnWidth(COL_ID, FromDIP(50));

	// We hide the thread name column if running it on an OS that doesn't
	// support the API, to avoid wasting screen space.
	if (hasThreadDescriptionAPI())
		SetColumnWidth(COL_NAME, FromDIP(150));
	else
		SetColumnWidth(COL_NAME, 0);

	RegisterListCtrlPersistence(this, "ThreadPickerList");
	ShowSortIndicator(COL_CPUUSAGE, false);

	picker = NULL;
	pid = 0;
	syminfo = NULL;
	updateThreads(NULL, 0, NULL);
}

void ThreadList::OnSelected(wxListEvent&)
{
	ok_button->Enable(true);
}

void ThreadList::OnDeSelected(wxListEvent&)
{
	if (GetFirstSelected() == wxNOT_FOUND)
		ok_button->Enable(false);
}

std::vector<unsigned> ThreadList::getSelectedThreads(bool all)
{
	std::vector<unsigned> selectedThreads;

	if(all) {
		selectedThreads.reserve(this->threads.size());
		for (auto& thread : threads)
		{
			selectedThreads.push_back(thread.tid);
		}
	}
	else
	{
		for (auto i = GetFirstSelected(); i != wxNOT_FOUND; i = GetNextSelected(i))
			selectedThreads.push_back(((Row *)GetItemData(i))->tid);
	}

	return selectedThreads;
}

static int ThreadComparator(wxIntPtr item1, wxIntPtr item2, wxIntPtr data)
{
	auto sort_column = ((ThreadList *)data)->GetSortIndicator();
	auto ascending = ((ThreadList *)data)->IsAscendingSortIndicator();
	auto a = (ThreadList::Row *)item1;
	auto b = (ThreadList::Row *)item2;
	if (!ascending)
		std::swap(a, b);

	switch (sort_column)
	{
	case ThreadList::COL_LOCATION:
		return a->location.compare(b->location);
	case ThreadList::COL_CPUUSAGE:
		return a->cpuUsage < b->cpuUsage ? -1 : a->cpuUsage > b->cpuUsage ? 1 : 0;
	case ThreadList::COL_TOTALCPU:
		return a->totalCpuTimeMs < b->totalCpuTimeMs   ? -1
			   : a->totalCpuTimeMs > b->totalCpuTimeMs ? 1
													   : 0;
	case ThreadList::COL_ID:
		return a->tid < b->tid ? -1 : a->tid > b->tid ? 1 : 0;
	case ThreadList::COL_NAME:
		return a->name.compare(b->name);
	case ThreadList::NUM_COLUMNS:
		break;
	}
	return 0;
}

void ThreadList::refresh()
{
	updateTimes();
	SortItems(ThreadComparator, (wxIntPtr)this);
	fillList();
}

void ThreadList::OnSort(wxListEvent& event)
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
	SortItems(ThreadComparator, wxIntPtr(this));
}

int ThreadList::getNumDisplayedThreads() {
	return std::min<int>(threads.size(), MAX_NUM_DISPLAYED_THREADS);
}

void ThreadList::fillList()
{
	Freeze();
	for (int i = 0; i < GetItemCount(); ++i)
	{
		Row *thread = (Row *)GetItemData(i);

		this->SetItem(i, COL_LOCATION, thread->location);

		wxString str;
		if (thread->cpuUsage >= 0)
			str = wxString::Format("%i%%", thread->cpuUsage);
		else
			str = "-";
		this->SetItem(i, COL_CPUUSAGE, str);

		if (thread->totalCpuTimeMs >= 0)
			str = wxString::Format("%0.1f s", (double)(thread->totalCpuTimeMs) / 1000);
		else
			str = "-";
		this->SetItem(i, COL_TOTALCPU, str);

		str = wxString::Format("%u", thread->tid);
		this->SetItem(i, COL_ID, str);

		this->SetItem(i, COL_NAME, thread->name);
	}
	Thaw();
}

void ThreadList::updateThreads(SleepyPicker *picker_, unsigned pid_, SymbolInfo *symInfo)
{
	DeleteAllItems();
	this->threads.clear();
	picker = NULL;

	ok_button->Enable(false);
	all_button->Enable(false);

	SleepyProcThreads list;
	if(picker_ != NULL && sleepy_picker_threads(picker_, &list) == SLEEPY_OK)
	{
		picker = picker_;
		this->pid = pid_;
		this->syminfo = symInfo;
		for (int i = 0; i < list.count; ++i)
			this->threads.push_back(Row{list.items[i].tid, list.items[i].cpu_percent,
										list.items[i].cpu_total_ms, wstr(list.items[i].name), L""});

		int numDisplayedThreads = getNumDisplayedThreads();
		for(int i=0; i<numDisplayedThreads; ++i)
		{
			this->InsertItem(i, "");
			SetItemPtrData(i, (wxUIntPtr)&threads[i]);
		}

		all_button->Enable(GetItemCount() != 0);

		updateTimes();
		SortItems(ThreadComparator, (wxIntPtr)this);
		fillList();
	}
}

void ThreadList::updateTimes()
{
	SleepyProcThreads list;
	if (!picker || sleepy_picker_threads(picker, &list) != SLEEPY_OK || list.count != (int)threads.size())
		return;

	for (int i = 0; i < list.count; ++i)
	{
		threads[i].cpuUsage = list.items[i].cpu_percent;
		threads[i].totalCpuTimeMs = list.items[i].cpu_total_ms;
	}

	for (int i = 0; i < GetItemCount(); ++i)
	{
		Row *thread = (Row *)GetItemData(i);

		if (thread->totalCpuTimeMs < 0)
			continue;

		thread->location = L"-";
		if (i < MAX_NUM_THREAD_LOCATIONS) {
			thread->location = getLocation(thread->tid);
		}
	}
}

// Samples the thread's stack in the target, which the picker API does not offer.
std::wstring ThreadList::getLocation(unsigned thread_id)
{
	PROFILER_ADDR profaddr = 0;
	try {
		std::map<CallStack, SAMPLE_TYPE> callstacks;
		Profiler profiler(pid, thread_id, callstacks);
		bool ok = profiler.sampleTarget(0, syminfo, false);
		if (ok && !profiler.targetExited() && callstacks.size() > 0)
		{
			const CallStack &stack = callstacks.begin()->first;
			profaddr = stack.addr[0];

			// Collapse functions down
			if (syminfo && stack.depth > 0)
			{
				for (size_t n=0;n<stack.depth;n++)
				{
					PROFILER_ADDR addr = stack.addr[n];
					std::wstring mod = syminfo->getModuleNameForAddr(addr);
					if (sleepy_is_os_module(sleepyStr(mod)))
					{
						profaddr = addr;
					} else {
						break;
					}
				}

				for (int n=(int)stack.depth-1;n>=0;n--)
				{
					std::wstring file;
					int line;
					PROFILER_ADDR addr = stack.addr[n];
					std::wstring loc = syminfo->getProcForAddr(addr, file, line);
					if (sleepy_is_os_function(sleepyStr(loc)))
					{
						profaddr = addr;
						break;
					}
				}
			}
		}
	} catch (ProfilerExcep &e)
	{
		// sampleTarget only throws when it could not resume the thread it suspended,
		// which leaves the target frozen for good. That is worth saying, but this runs
		// on a one second timer, so say it once rather than queueing a dialog per tick.
		static bool reported = false;
		if (!reported)
		{
			reported = true;
			wxLogWarning(L"Thread %lu is left suspended: %s", thread_id, e.what().c_str());
		}
	}

	if (profaddr && syminfo)
	{
		std::wstring file;
		int line;
		// Grab the name of the current IP location.
		return syminfo->getProcForAddr(profaddr, file, line);
	}

	return L"-";
}
