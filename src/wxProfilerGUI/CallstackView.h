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

#include <optional>
#include <vector>
#include <wx/window.h>

class CallstackView;
class wxAuiToolBar;
class wxListView;
class wxStaticTextTransparent;
class wxCommandEvent;
class wxListEvent;
class wxFileOutputStream;

class CallstackView : public wxWindow
{
	wxAuiToolBar			*toolBar;
	wxListView *listCtrl;

	enum ColumnType
	{
		COL_NAME,
		COL_MODULE,
		COL_SOURCEFILE,
		COL_SOURCELINE,
		COL_ADDRESS,
		MAX_COLUMNS
	};

	enum ToolId
	{
		TOOL_PREV,
		TOOL_NEXT,
		TOOL_EXPORT_CSV,
		TOOL_LABEL,
	};

	enum ListCtrl {
		LIST_CTRL = 1000
	};

	// What is kept of the capture's call stacks: its function, the position in the list,
	// the shown stack's addresses (to find it again), and what the rows stand for.
	std::optional<unsigned long long>		currAddress;
	unsigned long long						currFunction;
	size_t									callstackActive;
	size_t									callstackCount;
	std::vector<unsigned long long>			activeFrames;
	std::vector<unsigned long long>			frameAddresses, frameFunctions;
	wxString								callstackStats;

	void setupColumn(ColumnType id, int width, const wxString &name);
	// Queries the capture's call stacks again; keepActive finds the shown stack in them.
	void updateList(bool keepActive);
	void updateTools();
	void exportCSV(wxFileOutputStream &file);

public:
	CallstackView(wxWindow *parent);
	void OnSize(wxSizeEvent& event);
	void OnTool(wxCommandEvent &event);
	void OnSelected(wxListEvent& event);
	void OnContextMenu(wxContextMenuEvent& event);
	void showCallStack(std::optional<unsigned long long> address);
	void reset();
	void updateHighlight(const std::vector<unsigned long long> &functionAddresses);

	DECLARE_EVENT_TABLE()
};
