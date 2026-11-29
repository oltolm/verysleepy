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
#include "database.h"
#include <algorithm>
#include <cstddef>
#include <wx/gdicmn.h>
#include <wx/listbase.h>
#include <wx/types.h>
#include "contextmenu.h"
#include "palette.h"
#include "mainwin.h"
#include "persistentlistctrl.h"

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

ProcList::ProcList(wxWindow *parent, bool isroot, Database *database, const wxString& persistentName)
	: wxListView(parent, ProcList_List, wxDefaultPosition, wxDefaultSize,
				 wxLC_REPORT | wxLC_SINGLE_SEL | wxFULL_REPAINT_ON_RESIZE),
	  isroot(isroot),
	  updating(false),
	  database(database)
{
	this->isroot = isroot;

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

static int ProcComparator(wxIntPtr item1, wxIntPtr item2, wxIntPtr data)
{
	auto sort_column = ((ProcList *)data)->GetSortIndicator();
	auto ascending = ((ProcList *)data)->IsAscendingSortIndicator();
	auto a = (Database::Item *)item1;
	auto b = (Database::Item *)item2;
	Database *database = ((ProcList *)data)->getDatabase();
	if (!ascending)
		std::swap(a, b);

	int columnType = 0;
	for (int n = 0; n < ((ProcList *)data)->MAX_COLUMNS; ++n)
		if (((ProcList *)data)->columns[n].listctrl_column == sort_column)
			columnType = n;

	switch (columnType)
	{
	case ProcList::COL_NAME:
		return a->symbol->procname.compare(b->symbol->procname);
	case ProcList::COL_EXCLUSIVE:
	case ProcList::COL_EXCLUSIVEPCT:
	case ProcList::COL_SAMPLES:
	case ProcList::COL_CALLSPCT:
		if (a->exclusive != b->exclusive)
			return a->exclusive < b->exclusive ? -1 : a->exclusive > b->exclusive ? 1 : 0;
		return a->inclusive < b->inclusive ? -1 : a->inclusive > b->inclusive ? 1 : 0;
	case ProcList::COL_INCLUSIVE:
	case ProcList::COL_INCLUSIVEPCT:
		if (a->inclusive != b->inclusive)
			return a->inclusive < b->inclusive ? -1 : a->inclusive > b->inclusive ? 1 : 0;
		return a->exclusive < b->exclusive ? -1 : a->exclusive > b->exclusive ? 1 : 0;
	// Module and source file IDs are in first-seen order; sort by what the column shows.
	case ProcList::COL_MODULE:
		return database->getModuleName(a->symbol->module).compare(database->getModuleName(b->symbol->module));
	case ProcList::COL_SOURCEFILE:
		return database->getFileName(a->symbol->sourcefile).compare(database->getFileName(b->symbol->sourcefile));
	case ProcList::COL_SOURCELINE:
	{
		unsigned la = database->getAddrInfo(a->address)->sourceline;
		unsigned lb = database->getAddrInfo(b->address)->sourceline;
		if (la != lb)
			return la < lb ? -1 : 1;
		return a->address < b->address ? -1 : a->address > b->address ? 1 : 0;
	}
	case ProcList::COL_ADDRESS:
		return a->address < b->address ? -1 : a->address > b->address ? 1 : 0;
	case ProcList::MAX_COLUMNS:
		break;
	}
	return 0;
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
	SortItems(ProcComparator, (wxIntPtr)this);
}

void ProcList::OnContextMenu(wxContextMenuEvent& WXUNUSED(event))
{
	long focused = GetFocusedItem();
	if (focused == wxNOT_FOUND)
		return;
	const Database::Item *focusedItem = (const Database::Item *)GetItemData(focused);

	std::vector<Database::Address> selection;
	for (long i = GetFirstSelected(); i != wxNOT_FOUND; i = GetNextSelected(i))
		selection.push_back(((const Database::Item *)GetItemData(i))->symbol->address);

	FunctionMenu(this, database, focusedItem->symbol, selection);
}

void ProcList::showList(const Database::List &list_)
{
	std::unordered_map<Database::Address, int> item_state;
	for (long i = 0; i < GetItemCount(); i++)
		if (int state = GetItemState(i, wxLIST_STATE_FOCUSED | wxLIST_STATE_SELECTED))
		{
			const Database::Item *item = (const Database::Item *)GetItemData(i);
			item_state[item->address] = state;
		}

	this->list = list_;
	displayList(item_state);
	SortItems(ProcComparator, (wxIntPtr)this);
	// After sorting: before it, the row index is not where the row ends up.
	long focused = GetFocusedItem();
	if (focused != wxNOT_FOUND)
		EnsureVisible(focused);
}

void ProcList::displayList(const std::unordered_map<Database::Address, int> &item_state)
{
	Freeze();

	theMainWin->setProgress(L"Populating list...", list.items.size());
	const ViewState *viewstate = theMainWin->getViewState();

	int c = 0;
	for (auto & i : list.items)
	{
		const Database::Symbol *sym = i.symbol;

		if (isroot && set_get(viewstate->filtered, sym->address))
			continue;

		if (c == GetItemCount())
			InsertItem(c, sym->procname);
		else
			SetItem(c, COL_NAME, sym->procname);

		if (sym->isCollapseFunction || sym->isCollapseModule)
			SetItemTextColour(c, palette::collapsed());
		else if (i.inclusive == 0 && i.exclusive == 0)
			SetItemTextColour(c, palette::dimmed());
		else
			SetItemTextColour(c, GetTextColour());

		if (set_get(viewstate->highlighted, sym->address))
			SetItemBackgroundColour(c, palette::highlight());
		else
			SetItemBackgroundColour(c, GetBackgroundColour());

		const Database::AddrInfo *addrinfo = database->getAddrInfo(i.address);
		int state = map_get(item_state, i.address, 0);
		SetItemPtrData(c, (wxUIntPtr)&i);
		SetItemState(c, state, wxLIST_STATE_FOCUSED|wxLIST_STATE_SELECTED);

		wxString inclusive = wxString::Format("%0.2fs", i.inclusive);
		wxString exclusive = wxString::Format("%0.2fs", i.exclusive);
		wxString inclusivepercent = wxString::Format("%0.2f%%", list.totalcount > 0 ? i.inclusive * 100.0 / list.totalcount : 0.0);
		wxString exclusivepercent = wxString::Format("%0.2f%%", list.totalcount > 0 ? i.exclusive * 100.0 / list.totalcount : 0.0);

		setColumnValue(c, COL_EXCLUSIVE,	exclusive);
		setColumnValue(c, COL_INCLUSIVE,	inclusive);
		setColumnValue(c, COL_EXCLUSIVEPCT,	exclusivepercent);
		setColumnValue(c, COL_INCLUSIVEPCT,	inclusivepercent);
		setColumnValue(c, COL_SAMPLES,		exclusive);
		setColumnValue(c, COL_CALLSPCT,		exclusivepercent);
		setColumnValue(c, COL_MODULE,		database->getModuleName(sym->module));
		setColumnValue(c, COL_SOURCEFILE,	database->getFileName  (sym->sourcefile));
		setColumnValue(c, COL_SOURCELINE,	wxString::Format("%u", addrinfo->sourceline));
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

void ProcList::focusSymbol(const Database::Symbol *symbol)
{
	// If we use Freeze/Thaw here, we'll get an unpleasant blinking
	// even though the list is not being repopulated.
	if (updating) return;
	updating = true;

	for (long i = 0; i < GetItemCount(); i++)
	{
		Database::Item *item = (Database::Item *)GetItemData(i);
		if (item->symbol == symbol)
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

	const Database::Item *item = (const Database::Item *)GetItemData(event.GetIndex());
	if (isroot)
		theMainWin->inspectSymbol(item->address);
	else
		theMainWin->focusSymbol(item->address);

	updating = false;
}

void ProcList::OnActivated(wxListEvent& event)
{
	assert(GetWindowStyle() & wxLC_REPORT);

	const Database::Item *item = (const Database::Item *)GetItemData(event.GetIndex());
	if (!isroot)
		theMainWin->inspectSymbol(item->address);
}

void ProcList::updateHighlight(const std::vector<Database::Address>& addresses)
{
	const ViewState *viewstate = theMainWin->getViewState();
	for (int i = 0; i < GetItemCount(); ++i)
	{
		const auto addr = (Database::Item *)GetItemData(i);
		if (std::find(addresses.begin(), addresses.end(),
					  addr->symbol->address) != addresses.end())
		{
			if (set_get(viewstate->highlighted, addr->symbol->address))
				SetItemBackgroundColour(i, palette::highlight());
			else
				SetItemBackgroundColour(i, GetBackgroundColour());
		}
	}
}
