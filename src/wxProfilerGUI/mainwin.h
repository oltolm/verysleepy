/*=====================================================================
mainwin.h
---------
File created by ClassTemplate on Sun Mar 13 21:12:40 2005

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

#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <unordered_set>
#include <wx/frame.h>

class CallstackView;
class LogView;
class ProcList;
class SourceView;
class ThreadSamplesView;
class ThreadsView;
class wxAuiManager;
class wxAuiNotebook;
class wxAuiNotebookEvent;
class wxGauge;
class wxPanel;
class wxPropertyGrid;
class wxPropertyGridEvent;

/// Per-function view settings the capture knows nothing about, by function address.
struct ViewState
{
	std::unordered_set<unsigned long long> highlighted;
};

/*=====================================================================
MainWin
-------

=====================================================================*/
class MainWin : public wxFrame
{
public:
	/*=====================================================================
	MainWin
	-------

	=====================================================================*/
	// Takes over the capture.
	MainWin(const wxString& title, SleepyCapture *capture);

	virtual ~MainWin();

	// event handlers (these functions should _not_ be virtual)
	void OnClose(wxCloseEvent& event);
	void OnQuit(wxCommandEvent& event);
	void OnNew(wxCommandEvent& event);
	void OnOpen(wxCommandEvent& event);

	void OnSaveAs(wxCommandEvent& event);
	void OnExportAsCsv(wxCommandEvent& event);
	void OnExportAsCallgrind(wxCommandEvent& event);
	void OnExportAsSpeedscope(wxCommandEvent& event);
	void OnExportAsFlamegraph(wxCommandEvent& event);
	void OnLoadMinidumpSymbols(wxCommandEvent& event);
	void OnCollapseOS(wxCommandEvent& event);
	void OnStats(wxCommandEvent& event);
	void OnBack(wxCommandEvent& event);
	void OnBackUpdate(wxUpdateUIEvent& event);
	void OnForward(wxCommandEvent& event);
	void OnForwardUpdate(wxUpdateUIEvent& event);
	void OnResetToRoot(wxCommandEvent& event);
	void OnResetToRootUpdate(wxUpdateUIEvent& event);
	void OnResetLayout(wxCommandEvent& event);
	void OnResetFilters(wxCommandEvent& event);
	void OnFiltersChanged(wxPropertyGridEvent& event);
	void OnDocumentation(wxCommandEvent& event);
	void OnSupport(wxCommandEvent& event);
	void OnAbout(wxCommandEvent& event);

	/// The capture the views show. It is replaced when a file is opened, so do not keep it.
	SleepyCapture *getCapture() { return capture; }

	/// Called after loading a capture
	/// (after construction, and in OnOpen).
	/// Initialize anything capture-specific here.
	void reset();

	/// Rebuild every view from the capture, viewstate and the focused address.
	/// Call after any change to them. Does not reload the capture.
	void refresh();

	void clear();

	/// Switch selection to a given symbol.
	/// Does not repopulate the secondary views.
	/// Called when clicking on a particular symbol.
	void focusSymbol(unsigned long long address);

	/// Inspect a given symbol.
	/// Opens the corresponding symbol properties in all related views.
	/// Implies focusSymbol(symbol).
	/// Called when double-clicking on a particular symbol.
	void inspectSymbol(unsigned long long address, bool addtohistory=true);

	void focusThread(unsigned tid);

	/// Show only what is called by the function at the address (its function address).
	void setRoot(unsigned long long address);

	/// Count calls below the function or module as inside it (or no longer),
	/// which reloads the capture.
	void setOsFunction(const std::wstring& name, bool collapsed);
	void setOsModule(const std::wstring& name, bool collapsed);

	/// Called by SourceView to update the status bar.
	void setSourcePos(const std::wstring& currentfile, int currentline);

	const ViewState *getViewState() { return &viewstate; }

	void setFilter(const wxString &name, const wxString &value);
	void setHighlight(const std::vector<unsigned long long> &addresses, bool set);

	void refreshSelectedThreads();

	/// Non-modal (status bar) progress display
	void setProgress(const wchar_t *text, int max=0);
	void updateProgress(int pos);

private:
	wxPanel *panel;
	ProcList* proclist;
	ProcList* callers;
	ProcList* callees;
	ThreadSamplesView *threadSamples;
	CallstackView* callStack;
	SourceView* sourceview;
	LogView* log;
	SleepyCapture *capture;

	// Used by setSourcePos
	std::wstring currentfile;
	int currentline = -1;

	wxAuiManager *aui;
	wxAuiManager *auiTab1;
	wxAuiManager *auiFilter;
	wxString contentString;
	wxString defaultMainLayout;
	wxString defaultTabLayout;
	wxString defaultFilterLayout;

	wxAuiNotebook *mainViews;
	wxAuiNotebook *callViews;
	wxAuiNotebook *sourceAndLog;

	wxPropertyGrid *filters;

	ThreadsView *threads;

	wxMenuItem *collapseOSCalls;

	ViewState viewstate;

	std::deque<unsigned long long> history;
	size_t historyPos = 0;

	// What refresh() rebuilds from, besides the capture and viewstate.
	std::optional<unsigned long long> focused;		// inspected symbol
	std::optional<unsigned long long> sourceAddress;	// shown in the source view

	wxGauge *gauge;

	void buildFilterAutocomplete();

	/// Pass the filter settings in the wxPropertyGrid to the capture.
	void applyFilters();
	void resetFilters();

	void updateThreads();

	/// Reload the capture with the action (one that reloads it), as the settings that
	/// apply while loading, such as collapsing OS calls, need.
	/// Rebuilds the views, keeping the root, thread selection and history.
	void reload(const std::function<SleepyErr()>& action);

	void showSource(unsigned long long address);

	void updateStatusBar();

	void open(const wxString& filename);
	void OnMRUFile(wxCommandEvent& event);

	// any class wishing to process wxWindows events must use this macro
	DECLARE_EVENT_TABLE()
};

extern MainWin *theMainWin;
