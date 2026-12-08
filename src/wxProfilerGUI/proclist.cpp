/*=====================================================================
proclist.cpp
------------
File created by ClassTemplate on Tue Mar 15 21:13:18 2005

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
#include "proclist.h"

#include "../utils/container.h"
#include <algorithm>
#include <cstddef>
#include <wx/gdicmn.h>
#include <wx/listbase.h>
#include <wx/types.h>
#include "contextmenu.h"
#include "palette.h"
#include "mainwin.h"
#include "persistentlistctrl.h"
#include "profilergui.h"

enum
{
	ProcList_List = 1
};

BEGIN_EVENT_TABLE(ProcList, wxListCtrl)
EVT_LIST_ITEM_SELECTED(ProcList_List, ProcList::OnSelected)
EVT_LIST_ITEM_ACTIVATED(ProcList_List, ProcList::OnActivated)
EVT_LIST_COL_CLICK(wxID_ANY, ProcList::OnSort)
EVT_CONTEXT_MENU(ProcList::OnContextMenu)
END_EVENT_TABLE()

ProcList::ProcList(wxWindow *parent, Kind kind, const wxString& persistentName)
	: wxListView(parent, ProcList_List, wxDefaultPosition, wxDefaultSize,
				 wxLC_REPORT | wxLC_SINGLE_SEL | wxFULL_REPAINT_ON_RESIZE),
	  kind(kind),
	  isroot(kind == FUNCTIONS),
	  updating(false)
{

	for (int n=0;n<MAX_COLUMNS;n++)
		columns[n].listctrl_column = -1;

	if (isroot)
	{
		setupColumn(COL_NAME, 360, true, _T("Name"));
		setupColumn(COL_EXCLUSIVE, 70, false, _T("Exclusive"));
		setupColumn(COL_INCLUSIVE, 70, false, _T("Inclusive"));
		setupColumn(COL_EXCLUSIVEPCT, 70, false, _T("% Exclusive"));
		setupColumn(COL_INCLUSIVEPCT, 70, false, _T("% Inclusive"));
	} else {
		setupColumn(COL_NAME, 170, true, _T("Name"));
		setupColumn(COL_SAMPLES, 70, false, _T("Samples"));
		setupColumn(COL_CALLSPCT, 70, false, _T("% Calls"));
	}
	setupColumn(COL_MODULE, 70, true, _T("Module"));
	setupColumn(COL_SOURCEFILE, 270, true, _T("Source File"));
	setupColumn(COL_SOURCELINE, 40, true, _T("Source Line"));
	setupColumn(COL_ADDRESS, 100, true, _T("Address"));
	RegisterListCtrlPersistence(this, persistentName);

	ShowSortIndicator(columns[isroot ? COL_EXCLUSIVE : COL_SAMPLES].listctrl_column, false);
}

void ProcList::setupColumn(ColumnType id, int width, bool defsort, const wxString& name)
{
	int index = GetColumnCount();

	columns[id].name = name;
	columns[id].listctrl_column = index;
	columns[id].default_sort = defsort;

	wxListItem itemCol;
	itemCol.SetText(name);
	if (width >= 0)
		itemCol.SetWidth(FromDIP(width));
	InsertColumn(index, itemCol);
}

void ProcList::OnSort(wxListEvent& event)
{
	bool ascending = false;
	if (GetSortIndicator() == event.GetColumn())
	{
		// toggle if we clicked on the same column as last time
		ascending = GetUpdatedAscendingSortIndicator(event.GetColumn());
	}
	else
	{
		// if switching columns, start with the default sort for that column type
		for (const auto& column : columns)
			if (column.listctrl_column == event.GetColumn())
				ascending = column.default_sort;
	}

	ShowSortIndicator(event.GetColumn(), ascending);
	showList(listAddress);
}

void ProcList::OnContextMenu(wxContextMenuEvent& WXUNUSED(event))
{
	long focused = GetFocusedItem();
	if (focused == wxNOT_FOUND)
		return;

	std::vector<unsigned long long> selection;
	for (long i = GetFirstSelected(); i != wxNOT_FOUND; i = GetNextSelected(i))
		selection.push_back(rows[i].functionAddress);

	FunctionMenu(this, rows[focused].address, selection);
}

void ProcList::showList(std::optional<unsigned long long> address)
{
	listAddress = address;

	std::unordered_map<unsigned long long, int> item_state;
	for (long i = 0; i < GetItemCount(); i++)
		if (int state = GetItemState(i, wxLIST_STATE_FOCUSED | wxLIST_STATE_SELECTED))
			item_state[rows[i].address] = state;

	// The sort the column header shows.
	int columnType = COL_NAME;
	for (int n = 0; n < MAX_COLUMNS; ++n)
		if (columns[n].listctrl_column == GetSortIndicator())
			columnType = n;
	SleepySort sort = SLEEPY_SORT_NAME;
	switch (columnType)
	{
	case COL_EXCLUSIVE:
	case COL_EXCLUSIVEPCT:
	case COL_SAMPLES:
	case COL_CALLSPCT:
		sort = SLEEPY_SORT_EXCLUSIVE;
		break;
	case COL_INCLUSIVE:
	case COL_INCLUSIVEPCT:
		sort = SLEEPY_SORT_INCLUSIVE;
		break;
	case COL_MODULE:
		sort = SLEEPY_SORT_MODULE;
		break;
	case COL_SOURCEFILE:
		sort = SLEEPY_SORT_SOURCE_FILE;
		break;
	case COL_SOURCELINE:
		sort = SLEEPY_SORT_SOURCE_LINE;
		break;
	case COL_ADDRESS:
		sort = SLEEPY_SORT_ADDRESS;
		break;
	}

	SleepyCapture *capture = theMainWin->getCapture();
	SleepyFunctions list = {};
	SleepyErr err = SLEEPY_ERR_NOT_FOUND;
	if (isroot)
		err = sleepy_capture_functions(capture, sort, IsAscendingSortIndicator(), &list);
	else if (address && kind == CALLERS)
		err = sleepy_capture_callers(capture, *address, sort, IsAscendingSortIndicator(), &list);
	else if (address)
		err = sleepy_capture_callees(capture, *address, sort, IsAscendingSortIndicator(), &list);
	if (err != SLEEPY_OK)
		list = {};

	displayList(list, item_state);
	long focused = GetFocusedItem();
	if (focused != wxNOT_FOUND)
		EnsureVisible(focused);
}

void ProcList::displayList(const SleepyFunctions &list, const std::unordered_map<unsigned long long, int> &item_state)
{
	Freeze();

	theMainWin->setProgress(L"Populating list...", list.count);
	const ViewState *viewstate = theMainWin->getViewState();

	rows.clear();
	int c = 0;
	for (int n = 0; n < list.count; n++)
	{
		const SleepyFunction &i = list.items[n];

		if (c == GetItemCount())
			InsertItem(c, wstr(i.name));
		else
			SetItem(c, COL_NAME, wstr(i.name));

		if (i.collapsed)
			SetItemTextColour(c, palette::collapsed());
		else if (i.inclusive == 0 && i.exclusive == 0)
			SetItemTextColour(c, palette::dimmed());
		else
			SetItemTextColour(c, GetTextColour());

		if (set_get(viewstate->highlighted, i.function_address))
			SetItemBackgroundColour(c, palette::highlight());
		else
			SetItemBackgroundColour(c, GetBackgroundColour());

		int state = map_get(item_state, i.address, 0);
		rows.push_back({i.address, i.function_address});
		SetItemState(c, state, wxLIST_STATE_FOCUSED|wxLIST_STATE_SELECTED);

		wxString inclusive = wxString::Format("%0.2fs", i.inclusive);
		wxString exclusive = wxString::Format("%0.2fs", i.exclusive);
		wxString inclusivepercent = wxString::Format("%0.2f%%", i.inclusive_pct);
		wxString exclusivepercent = wxString::Format("%0.2f%%", i.exclusive_pct);

		setColumnValue(c, COL_EXCLUSIVE,	exclusive);
		setColumnValue(c, COL_INCLUSIVE,	inclusive);
		setColumnValue(c, COL_EXCLUSIVEPCT,	exclusivepercent);
		setColumnValue(c, COL_INCLUSIVEPCT,	inclusivepercent);
		setColumnValue(c, COL_SAMPLES,		exclusive);
		setColumnValue(c, COL_CALLSPCT,		exclusivepercent);
		setColumnValue(c, COL_MODULE,		wstr(i.module));
		setColumnValue(c, COL_SOURCEFILE,	wstr(i.source_file));
		setColumnValue(c, COL_SOURCELINE,	wxString::Format("%u", i.source_line));
		setColumnValue(c, COL_ADDRESS,	    wxString::Format("%#llx", i.address));

		theMainWin->updateProgress(c);

		c++;
	}

	while (GetItemCount() > c)
		DeleteItem(GetItemCount()-1);

	Thaw();
	theMainWin->setProgress(NULL);
}

void ProcList::setColumnValue(int row, ColumnType id, const wxString &value)
{
	int listcol = columns[id].listctrl_column;
	if (listcol != -1)
		SetItem(row, listcol, value);
}

void ProcList::focusSymbol(unsigned long long functionAddress)
{
	// If we use Freeze/Thaw here, we'll get an unpleasant blinking
	// even though the list is not being repopulated.
	if (updating) return;
	updating = true;

	for (long i = 0; i < GetItemCount(); i++)
	{
		if (rows[i].functionAddress == functionAddress)
		{
			Select(i);
			Focus(i);
		}
		else
		{
			Select(i, false);
		}
	}

	updating = false;
}

void ProcList::OnSelected(wxListEvent& event)
{
	if (IsFrozen() || updating)
		return; // the list is being populated or updated
	updating = true;

	assert(GetWindowStyle() & wxLC_REPORT);

	unsigned long long address = rows[event.GetIndex()].address;
	if (isroot)
		theMainWin->inspectSymbol(address);
	else
		theMainWin->focusSymbol(address);

	updating = false;
}

void ProcList::OnActivated(wxListEvent& event)
{
	assert(GetWindowStyle() & wxLC_REPORT);

	if (!isroot)
		theMainWin->inspectSymbol(rows[event.GetIndex()].address);
}

void ProcList::updateHighlight(const std::vector<unsigned long long>& functionAddresses)
{
	const ViewState *viewstate = theMainWin->getViewState();
	for (int i = 0; i < GetItemCount(); ++i)
	{
		const unsigned long long addr = rows[i].functionAddress;
		if (std::find(functionAddresses.begin(), functionAddresses.end(), addr) != functionAddresses.end())
		{
			if (set_get(viewstate->highlighted, addr))
				SetItemBackgroundColour(i, palette::highlight());
			else
				SetItemBackgroundColour(i, GetBackgroundColour());
		}
	}
}
