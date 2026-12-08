/*=====================================================================
threadsview.h
------------

Copyright (C) Very Sleepy authors and contributors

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

#include <optional>
#include <string>
#include <vector>
#include <wx/listctrl.h>
#include <wx/timer.h>

class ThreadsView : public wxListView
{
public:
	ThreadsView(wxWindow *parent);

	void OnSelected(wxListEvent &event);
	void OnDeSelected(wxListEvent &event);
	void OnSort(wxListEvent &event);
	void OnTimer(wxTimerEvent &event);

	void updateList();

	std::vector<unsigned> getSelectedThreads();
	void clearSelectedThreads();

	void focusThread(unsigned tid);

	struct ThreadRow
	{
		unsigned tid;
		std::wstring name;
	};

	enum ColumnType {
		COL_TID,
		COL_NAME,
		MAX_COLUMNS,
	};

private:
	std::vector<ThreadRow> threads;

	wxTimer selectionTimer;

	void startSelectionTimer();
	void getThreadsFromCapture();
	void fillList();

	DECLARE_EVENT_TABLE()
};

class ThreadSamplesView : public wxListView
{
public:
	ThreadSamplesView(wxWindow *parent);

	void OnSort(wxListEvent &event);
	void OnActivated(wxListEvent &event);

	/// The per-thread samples of the function at the address (none: empty).
	void showList(std::optional<unsigned long long> address);
	void reset();

	enum ColumnType {
		COL_TID,
		COL_NAME,
		COL_EXCLUSIVE,
		COL_INCLUSIVE,
		COL_EXCLUSIVEPCT,
		COL_INCLUSIVEPCT,
		MAX_COLUMNS,
	};

	struct ThreadRow {
		unsigned tid;
		std::wstring name;
		double exclusive, inclusive;
	};

private:
	double totalCount;
	std::vector<ThreadRow> threads;

	void fillList();

	DECLARE_EVENT_TABLE()
};

enum {
	THREADS_VIEW = 5107,
	THREADS_VIEW_TIMER,
	THREAD_SAMPLES_VIEW,
};
