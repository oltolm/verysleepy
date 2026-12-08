/*=====================================================================
launchdlg.cpp
----------------

Copyright (C) Johan Kohler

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

#include "CallstackView.h"
#include <algorithm>
#include <cstddef>
#include <wx/aui/auibar.h>
#include <wx/filedlg.h>
#include <wx/dcclient.h>
#include <wx/gdicmn.h>
#include <wx/log.h>
#include <wx/sizer.h>
#include <wx/txtstrm.h>
#include <wx/wfstream.h>
#include <wx/listctrl.h>
#include "contextmenu.h"
#include "mainwin.h"
#include "persistentlistctrl.h"
#include "profilergui.h"
#include "../utils/container.h"
#include "../utils/stringutils.h"
#include "palette.h"

BEGIN_EVENT_TABLE(CallstackView, wxWindow)
EVT_SIZE(CallstackView::OnSize)
EVT_TOOL_RANGE(0,10,CallstackView::OnTool)
EVT_LIST_ITEM_SELECTED(LIST_CTRL, CallstackView::OnSelected)
EVT_CONTEXT_MENU(CallstackView::OnContextMenu)
END_EVENT_TABLE()

CallstackView::CallstackView(wxWindow *parent)
:	wxWindow(parent,wxID_ANY), currFunction(0), callstackActive(0), callstackCount(0)
{
	listCtrl = new wxListView(this, LIST_CTRL, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
	setupColumn(COL_NAME,			170,	_T("Name"));
	setupColumn(COL_MODULE,			70,		_T("Module"));
	setupColumn(COL_SOURCEFILE,		270,	_T("Source File"));
	setupColumn(COL_SOURCELINE,		40,		_T("Source Line"));
	setupColumn(COL_ADDRESS,		100,	_T("Address"));
	RegisterListCtrlPersistence(listCtrl, "CallStackList");

	toolBar =
		new wxAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxAUI_TB_NO_AUTORESIZE);
	toolBar->AddTool(TOOL_PREV, "-", wxBITMAP_PNG(button_prev), _T("Previous"));
	toolBar->AddTool(TOOL_NEXT, "+", wxBITMAP_PNG(button_next), _T("Next"));
	toolBar->AddTool(TOOL_EXPORT_CSV, "CSV", wxBITMAP_PNG(button_exportcsv), _T("Export as CSV"));
	toolBar->AddLabel(TOOL_LABEL);

	toolBar->Realize();

	wxBoxSizer *sizer = new wxBoxSizer( wxVERTICAL );
	sizer->Add(toolBar,wxSizerFlags(0).Expand());
	sizer->Add(listCtrl,wxSizerFlags(1).Expand());
	SetSizer(sizer);
	sizer->SetSizeHints(this);
}

void CallstackView::OnSelected(wxListEvent& event)
{
	long itemSelected = event.GetIndex();
	if (callstackActive < callstackCount && (size_t)itemSelected < frameAddresses.size())
	{
		theMainWin->focusSymbol(frameAddresses[itemSelected]);
	}
}

void CallstackView::OnSize(wxSizeEvent& WXUNUSED(event))
{
	Layout();
}

void CallstackView::setupColumn(ColumnType index, int width, const wxString &name)
{
	wxListItem itemCol;
	itemCol.SetText(name);
	if (width >= 0)
		itemCol.SetWidth(FromDIP(width));
	listCtrl->InsertColumn(index, itemCol);
}

void CallstackView::showCallStack(std::optional<unsigned long long> address)
{
	SleepyFunction function;
	if (!address || sleepy_capture_function(theMainWin->getCapture(), *address, &function) != SLEEPY_OK)
	{
		reset();
		return;
	}

	// No early return for an unchanged function: the root or thread filter may have changed.
	currAddress = address;
	currFunction = function.function_address;
	updateList(true);
}

void CallstackView::reset()
{
	callstackCount = 0;
	callstackActive = 0;
	activeFrames.clear();
	frameAddresses.clear();
	frameFunctions.clear();
	callstackStats.clear();
	currAddress.reset();
	listCtrl->DeleteAllItems();
	updateTools();
}

void CallstackView::updateTools()
{
	toolBar->EnableTool(TOOL_PREV,callstackActive != 0);
	toolBar->EnableTool(TOOL_NEXT, callstackCount != 0 && callstackActive < callstackCount-1);
	toolBar->EnableTool(TOOL_EXPORT_CSV,callstackCount != 0);
	toolBar->SetToolLabel(TOOL_LABEL, callstackStats);
	toolBar->Realize();
	toolBar->Refresh();
}

void CallstackView::updateList(bool keepActive)
{
	SleepyCallstacks stacks = {};
	if (!currAddress || sleepy_capture_callstacks(theMainWin->getCapture(), *currAddress, &stacks) != SLEEPY_OK)
		stacks = {};
	callstackCount = stacks.count;

	if (keepActive)
	{
		callstackActive = 0;
		for (int i = 0; i < stacks.count; i++)
		{
			const SleepyCallstack &stack = stacks.items[i];
			if (std::equal(activeFrames.begin(), activeFrames.end(), stack.frames, stack.frames + stack.frame_count,
						   [](unsigned long long a, const SleepyFrame &b) { return a == b.address; }))
			{
				callstackActive = i;
				break;
			}
		}
	}

	const SleepyCallstack *now = NULL;
	if(callstackActive < callstackCount)
		now = &stacks.items[callstackActive];
	if(now) {
		callstackStats = wxString::Format("Call stack %d of %d | Accounted for %0.2fs (%0.2f%%)",
			(int)(callstackActive+1),(int)callstackCount,now->samples,now->percent);
	} else {
		callstackStats = wxString("");
	}

	updateTools();

	activeFrames.clear();
	if(!now)
		return;

	const ViewState *viewstate = theMainWin->getViewState();

	frameAddresses.clear();
	frameFunctions.clear();
	for (int i = 0; i < now->frame_count; i++)
	{
		const SleepyFrame &frame = now->frames[i];

		if (i == listCtrl->GetItemCount())
			listCtrl->InsertItem(i, wstr(frame.name));
		else
			listCtrl->SetItem(i, COL_NAME, wstr(frame.name));

		if (frame.collapsed)
			listCtrl->SetItemTextColour(i, palette::collapsed());
		else
			listCtrl->SetItemTextColour(i, listCtrl->GetTextColour());

		if (set_get(viewstate->highlighted, frame.function_address))
			listCtrl->SetItemBackgroundColour(i, palette::highlight());
		else
			listCtrl->SetItemBackgroundColour(i, listCtrl->GetBackgroundColour());

		listCtrl->SetItem(i, COL_MODULE    , wstr(frame.module));
		listCtrl->SetItem(i, COL_SOURCEFILE, wstr(frame.source_file));
		listCtrl->SetItem(i, COL_SOURCELINE, wxString::Format("%d", frame.source_line));
		listCtrl->SetItem(i, COL_ADDRESS   , wxString::Format("%#llx", frame.address));

		wxFont font = listCtrl->GetFont();
		if(frame.function_address == currFunction)
			font.SetWeight(wxFONTWEIGHT_BOLD);
		else
			font.SetWeight(wxFONTWEIGHT_NORMAL);

		listCtrl->SetItemFont(i, font);
		listCtrl->Select(i, false);
		activeFrames.push_back(frame.address);
		frameAddresses.push_back(frame.address);
		frameFunctions.push_back(frame.function_address);
	}

	while (listCtrl->GetItemCount() > now->frame_count)
		listCtrl->DeleteItem(listCtrl->GetItemCount()-1);
}

void CallstackView::exportCSV(wxFileOutputStream &file)
{
	SleepyCallstacks stacks = {};
	if (!currAddress || sleepy_capture_callstacks(theMainWin->getCapture(), *currAddress, &stacks) != SLEEPY_OK ||
		callstackActive >= (size_t)stacks.count)
		return;
	const SleepyCallstack &now = stacks.items[callstackActive];

	wxTextOutputStream txt(file);

	int columnCount = listCtrl->GetColumnCount();

	for (int columnIndex = 0; columnIndex < columnCount; columnIndex++)
	{
		wxListItem column;
		column.SetMask(wxLIST_MASK_TEXT);
		listCtrl->GetColumn(columnIndex, column);
		writeQuote(txt, column.GetText().ToStdWstring(), '"');
		txt << ((columnIndex == (columnCount - 1)) ? "\n" : ",");
	}

	for(int rowIndex = 0; rowIndex < now.frame_count; rowIndex++)
	{
		const SleepyFrame &frame = now.frames[rowIndex];
		std::wstring cells[MAX_COLUMNS];
		cells[COL_NAME] = wstr(frame.name);
		cells[COL_MODULE] = wstr(frame.module);
		cells[COL_SOURCEFILE] = wstr(frame.source_file);
		cells[COL_SOURCELINE] = wxString::Format("%d", frame.source_line).ToStdWstring();
		cells[COL_ADDRESS] = wxString::Format("%#llx", frame.address).ToStdWstring();
		for(int columnIndex = 0; columnIndex < columnCount; columnIndex++ )
		{
			writeQuote(txt, cells[columnIndex], '"');
			txt << ((columnIndex == (columnCount - 1)) ? "\n" : ",");
		}
	}
}

void CallstackView::OnTool(wxCommandEvent &event)
{
	if(event.GetId() == TOOL_PREV) {
		callstackActive--;
		updateList(false);
	}
	if(event.GetId() == TOOL_NEXT) {
		callstackActive++;
		updateList(false);
	}
	if(event.GetId() == TOOL_EXPORT_CSV) {
		wxFileDialog dlg(this, "Export Callstack As", wxEmptyString, "callstack.csv",
						 "CSV Files (*.csv)|*.csv", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
		if (dlg.ShowModal() != wxID_CANCEL)
		{
			wxFileOutputStream file(dlg.GetPath());
			if(!file.IsOk())
			{
				wxLogSysError("Could not export profile data.\n");
				return;
			}
			exportCSV(file);
		}
	}
}

void CallstackView::OnContextMenu(wxContextMenuEvent& WXUNUSED(event))
{
	long focused = listCtrl->GetFocusedItem();
	if (focused == wxNOT_FOUND)
		return;

	std::vector<unsigned long long> selection;
	for (long i = listCtrl->GetFirstSelected(); i != wxNOT_FOUND; i = listCtrl->GetNextSelected(i))
		selection.push_back(frameFunctions[i]);

	FunctionMenu(listCtrl, frameAddresses[focused], selection);
}

void CallstackView::updateHighlight(
	const std::vector<unsigned long long>& functionAddresses)
{
	const ViewState *viewstate = theMainWin->getViewState();

	for (int i = 0; i < listCtrl->GetItemCount(); ++i)
	{
		const unsigned long long function = frameFunctions[i];
		if (std::find(functionAddresses.begin(), functionAddresses.end(), function) != functionAddresses.end())
		{
			if (set_get(viewstate->highlighted, function))
				listCtrl->SetItemBackgroundColour(i, palette::highlight());
			else
				listCtrl->SetItemBackgroundColour(
					i, listCtrl->GetBackgroundColour());
		}
	}
}
