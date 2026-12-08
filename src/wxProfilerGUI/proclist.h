/*=====================================================================
proclist.h
----------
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
#pragma once

#include "../core/sleepyapi.h"
#include <optional>
#include <unordered_map>
#include <vector>
#include <wx/listctrl.h>

/*=====================================================================
ProcList
--------

=====================================================================*/
class ProcList : public wxListView
{
public:
	enum Kind
	{
		FUNCTIONS,
		CALLERS,
		CALLEES
	};

	ProcList(wxWindow *parent, Kind kind, const wxString& persistentName);

	void OnSelected(wxListEvent& event);
	void OnActivated(wxListEvent& event);
	void OnSort(wxListEvent& event);
	void OnContextMenu(wxContextMenuEvent& event);

	/// Recreates the GUI list from the capture, in the list's sort order. Preserves
	/// selection. The callers and callees lists show those of the address (none: empty).
	void showList(std::optional<unsigned long long> address = std::nullopt);

	void focusSymbol(unsigned long long functionAddress);
	void updateHighlight(const std::vector<unsigned long long> &functionAddresses);

	struct Column
	{
		wxString name;
		int listctrl_column;
		bool default_sort;
	};

	enum ColumnType
	{
		COL_NAME,
		COL_EXCLUSIVE,
		COL_INCLUSIVE,
		COL_EXCLUSIVEPCT,
		COL_INCLUSIVEPCT,
		COL_SAMPLES,
		COL_CALLSPCT,
		COL_MODULE,
		COL_SOURCEFILE,
		COL_SOURCELINE,
		COL_ADDRESS,
		MAX_COLUMNS
	};

	Column columns[MAX_COLUMNS];

private:
	// What a row stands for; the capture's rows are not kept.
	struct Row
	{
		unsigned long long address, functionAddress;
	};
	std::vector<Row> rows;
	std::optional<unsigned long long> listAddress;

	Kind kind;
	bool isroot; // Are we the main proc list?
	bool updating; // Is a selection update in progress? (ignore selection events)

	void setupColumn(ColumnType id, int width, bool defsort, const wxString& name);
	void setColumnValue(int row, ColumnType id, const wxString &value);

	/// Displays the capture's rows. Preserves selection.
	void displayList(const SleepyFunctions &list, const std::unordered_map<unsigned long long, int> &item_state);

	DECLARE_EVENT_TABLE()
};
