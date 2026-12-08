/*=====================================================================
mainwin.cpp
-----------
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
#include "mainwin.h"

#include "../utils/container.h"
#include "../utils/stringutils.h"
#include "CallstackView.h"
#include <algorithm>
#include <optional>
#include <wx/aui/auibook.h>
#include <wx/aui/framemanager.h>
#include <wx/gdicmn.h>
#include <wx/hashset.h>
#include <wx/menu.h>
#include <wx/filedlg.h>
#include <wx/gauge.h>
#include <wx/progdlg.h>
#include <wx/propgrid/propgrid.h>
#include "appinfo.h"
#include "version.h"
#include "logview.h"
#include "proclist.h"
#include "profilergui.h"
#include "sourceview.h"
#include "threadsview.h"
#include <cmath>
#include <sstream>
#include <shellapi.h>
#include <wx/txtstrm.h>
#include <wx/wfstream.h>

MainWin *theMainWin;

// IDs for the controls and the menu commands
enum
{
	// menu items
	MainWin_Quit = 1,
	MainWin_New,
	MainWin_Open,
	MainWin_SaveAs,
	MainWin_ExportAsCsv,
	MainWin_ExportAsCallgrind,
	MainWin_ExportAsSpeedscope,
	MainWin_ExportAsFlamegraph,
	MainWin_LoadMinidumpSymbols,
	MainWin_View_Back,
	MainWin_View_Forward,
	MainWin_View_Collapse_OS,
	MainWin_View_Stats,
	MainWin_ResetToRoot,
	MainWin_ResetLayout,
	MainWin_Filters,
	MainWin_ResetFilters,
	MainWin_Help_Documentation,
	MainWin_Help_Support,
	MainWin_Recent,

	// it is important for the id corresponding to the "About" command to have
	// this standard value as otherwise it won't be handled properly under Mac
	// (where it is special and put into the "Apple" menu)
	MainWin_Help_About = wxID_ABOUT
};

MainWin::MainWin(const wxString& title,
				 SleepyCapture *capture)
				 :	wxFrame()
{
	assert(!theMainWin);
	theMainWin = this;
	wxString str;
	long style = wxDEFAULT_FRAME_STYLE;

	wxSize size = wxGetDisplaySize();
	wxSize size_rest = size * 0.125f;
	size.Scale(0.75f, 0.75f);

	wxPoint pos(size_rest.x, size_rest.y);

	if (config.Read("MainWinMaximized", 0L))
		style |= wxMAXIMIZE;
	pos.x = config.Read("MainWinX", (long)pos.x);
	pos.y = config.Read("MainWinY", (long)pos.x);
	size.x = config.Read("MainWinW", (long)size.x);
	size.y = config.Read("MainWinH", (long)size.y);

	Create(NULL, wxID_ANY, title, pos, size, style);

	panel = NULL;
	proclist = NULL;
	sourceview = NULL;
	this->capture = capture;

	// set the frame icon
	SetIcon(sleepy_icon);

	// create a menu bar
	wxMenu *menuFile = new wxMenu;
	menuFile->Append(MainWin_New, _T("&New\tCtrl-N"), _T("Starts a new profile"));
	menuFile->Append(MainWin_Open, _T("&Open...\tCtrl-O"), _T("Opens an existing profile"));
	menuFile->Append(MainWin_SaveAs, _T("Save &As...\tCtrl-S"), _T("Saves the profile data to a file"));
	menuFile->Append(MainWin_ExportAsCsv, _T("&Export as CSV..."), _T("Export the profile data to a CSV file"));
	menuFile->Append(MainWin_ExportAsCallgrind, _T("&Export as Callgrind..."), _T("Export the profile data to a Callgrind file"));
	menuFile->Append(MainWin_ExportAsSpeedscope, _T("&Export as speedscope..."),
					 _T("Export the profile data to a speedscope file"));
	menuFile->Append(MainWin_ExportAsFlamegraph, _T("&Export as Flamegraph..."),
					 _T("Export the profile data to a folded stack file for flamegraph.pl or flamelens"));
	menuFile->AppendSeparator();
	SleepyStats stats = {};
	(void)sleepy_capture_statistics(capture, &stats);
	menuFile->Append(MainWin_LoadMinidumpSymbols,_T("Load symbols from &minidump"), _T("Loads symbols for modules recorded in the minidump included with this capture."))
		->Enable(stats.has_minidump);

	auto recent = new wxMenu;
	menuFile->Append(MainWin_Recent, _T("&Recent files"), recent);
	wxGetApp().getFileHistory()->UseMenu(recent);

	if (wxGetApp().getFileHistory()->GetCount() == 0)
		menuFile->Enable(MainWin_Recent, false);

	wxGetApp().getFileHistory()->AddFilesToMenu(recent);

	menuFile->AppendSeparator();
	menuFile->Append(MainWin_Quit, _T("E&xit\tAlt-X"), _T("Quit this program"));

	// View options and layout.
	wxMenu *menuView = new wxMenu;
	menuView->Append(MainWin_View_Back,_T("Back\tAlt-Left"), _T("Go back to the previously-visited symbol"));
	menuView->Append(MainWin_View_Forward,_T("Forward\tAlt-Right"), _T("Go forward in history (undo \"Back\")"));
	menuView->AppendSeparator();
	menuView->Append(MainWin_View_Stats,_T("Show Profiling Statistics"), _T("Shows any extra information logged while profiling"));
	collapseOSCalls = menuView->AppendCheckItem(MainWin_View_Collapse_OS,_T("&Hide Collapsed Functions"), _T("Hide functions nested inside system calls"));
	collapseOSCalls->Check(config.Read("MainWinCollapseOS",1)!=0);
	menuView->Append(MainWin_ResetToRoot , _T("Reset Profile &Root"), _T("Resets the root so that the entire profile is shown"));
	menuView->Append(MainWin_ResetLayout, _T("Reset Window Layout"),
					 _T("Restores the default pane arrangement"));
	menuView->Append(MainWin_ResetFilters, _T("Reset Filters"), _T("Resets all the view filters"));

	// the "About" item should be in the help menu
	wxMenu *helpMenu = new wxMenu;
	helpMenu->Append(MainWin_Help_Documentation, _T("&Documentation\tF1"), _T("Visit the on-line documentation wiki on GitHub"));
	helpMenu->Append(MainWin_Help_Support, _T("&Support"), _T("Visit the on-line issue list on GitHub"));
	helpMenu->AppendSeparator();
	helpMenu->Append(MainWin_Help_About, _T("&About..."), _T("Show about dialog"));

	// now append the freshly created menu to the menu bar...
	wxMenuBar *menuBar = new wxMenuBar();
	menuBar->Append(menuFile, _T("&File"));
	menuBar->Append(menuView, _T("&View"));
	menuBar->Append(helpMenu, _T("&Help"));

	// ... and attach this menu bar to the frame
	SetMenuBar(menuBar);

	CreateStatusBar(2);
	gauge = NULL;

	// Construct the docking panes
	wxSize clientSize = GetClientSize();
	const int minSidePaneWidth = FromDIP(220);
	const int minBottomPaneHeight = FromDIP(180);
	const int leftPaneWidth = std::max(minSidePaneWidth, clientSize.GetWidth() * 3 / 10);
	const int rightPaneWidth = std::max(minSidePaneWidth, clientSize.GetWidth() / 3);
	const int bottomPaneHeight = std::max(minBottomPaneHeight, clientSize.GetHeight() / 3);

	const unsigned int paneHintFlags = wxAUI_MGR_TRANSPARENT_HINT | wxAUI_MGR_TRANSPARENT_DRAG;
	const unsigned int mainAuiFlags = paneHintFlags | wxAUI_MGR_LIVE_RESIZE;
	aui = new wxAuiManager(this, mainAuiFlags);

	// Create the windows
	mainViews =
		new wxAuiNotebook(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
						  wxAUI_NB_TOP | wxAUI_NB_TAB_SPLIT | wxAUI_NB_TAB_MOVE |
							  wxAUI_NB_TAB_EXTERNAL_MOVE | wxAUI_NB_SCROLL_BUTTONS | wxNO_BORDER);
	proclist = new ProcList(mainViews, ProcList::FUNCTIONS, "FunctionsList");

	sourceAndLog = new wxAuiNotebook(this,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxAUI_NB_TOP|wxAUI_NB_TAB_SPLIT|wxAUI_NB_TAB_MOVE|wxAUI_NB_SCROLL_BUTTONS|wxNO_BORDER);
	sourceview = new SourceView(sourceAndLog);
	aui->AddPane(sourceAndLog, wxAuiPaneInfo()
								   .DefaultPane()
								   .Name(wxT("SourceAndLog"))
								   .Caption(wxT("Source / Log"))
								   .CaptionVisible(true)
								   .CloseButton(false)
								   .Movable(false)
								   .Dockable(false)
								   .Floatable(false)
								   .Resizable(true)
								   .Gripper(false)
								   .GripperTop(false)
								   .PinButton(false)
								   .Bottom()
								   .Layer(0)
								   .MinSize(wxDefaultCoord, minBottomPaneHeight)
								   .BestSize(clientSize.GetWidth() * 2 / 3, bottomPaneHeight)
								   .Row(0)
								   .Position(0));

	callViews = new wxAuiNotebook(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
								  wxAUI_NB_TOP | wxAUI_NB_TAB_SPLIT | wxAUI_NB_TAB_MOVE |
									  wxAUI_NB_SCROLL_BUTTONS | wxNO_BORDER | wxNO_BORDER);
	wxWindow *splitWindow = new wxWindow(callViews, wxID_ANY);
	wxWindow *splitFilters = new wxWindow(callViews, wxID_ANY);

	callers  = new ProcList(splitWindow, ProcList::CALLERS, "CallersList");
	callees  = new ProcList(splitWindow, ProcList::CALLEES, "CalleesList");
	threadSamples = new ThreadSamplesView(splitWindow);
	callStack = new CallstackView(callViews);

	// Set up the filters (search) view
	filters = new wxPropertyGrid(splitFilters, MainWin_Filters);

	filters->Append( new wxPropertyCategory("Main") );

	filters->Append( new wxStringProperty( "Function Name", "procname", "" ) );
	filters->Append( new wxStringProperty( "Module", "module", "" ) );
	filters->Append( new wxStringProperty( "Source File", "sourcefile", "" ) );

	threads = new ThreadsView(splitFilters);
	updateThreads();

	sourceAndLog->AddPage(sourceview,wxT("Source"));
	log = new LogView(sourceAndLog);
	sourceAndLog->AddPage(log,wxT("Log"));
	mainViews->AddPage(proclist, wxT("Functions"), true);

	callViews->AddPage(splitWindow,wxT("Averages"));
	callViews->AddPage(callStack,wxT("Call Stacks"));
	callViews->AddPage(splitFilters,wxT("Filters"));
	//callViews->AddPage(threads, wxT("Threads"));

	aui->AddPane(mainViews,
				 wxAuiPaneInfo()
					 .CenterPane()
					 .Name(wxT("MainViewsPane"))
					 .Caption(wxT("Main Views"))
					 .CaptionVisible(true)
					 .CloseButton(false)
					 .Movable(false)
					 .Dockable(false)
					 .Floatable(false)
					 .Resizable(true)
					 .Gripper(false)
					 .GripperTop(false)
					 .PinButton(false)
					 .MinSize(std::max(minSidePaneWidth, leftPaneWidth), FromDIP(240))
					 .BestSize(clientSize.GetWidth() * 2 / 5, clientSize.GetHeight() * 2 / 3));

	aui->AddPane(callViews, wxAuiPaneInfo()
								.DefaultPane()
								.Name(wxT("DetailsPane"))
								.Caption(wxT("Details"))
								.CaptionVisible(true)
								.CloseButton(false)
								.Movable(false)
								.Dockable(false)
								.Floatable(false)
								.Resizable(true)
								.Gripper(false)
								.GripperTop(false)
								.PinButton(false)
								.Right()
								.Layer(0)
								.Row(0)
								.Position(2)
								.MinSize(minSidePaneWidth, wxDefaultCoord)
								.BestSize(rightPaneWidth, clientSize.GetHeight() * 2 / 3)
								.PaneBorder(false));

	auiTab1 = new wxAuiManager(splitWindow, paneHintFlags);
	auiTab1->AddPane(callers, wxAuiPaneInfo()
		.Name(wxT("CalledFrom"))
		.Caption(wxT("Called From"))
		.CloseButton(false)
		.Left()
		.BestSize(rightPaneWidth / 3, wxDefaultCoord)
		.PaneBorder(false)
		);

	auiTab1->AddPane(callees, wxAuiPaneInfo()
		.Name("ChildCalls")
		.Caption(wxT("Child Calls"))
		.CloseButton(false)
		.Center()
		.PaneBorder(false)
		);

	auiTab1->AddPane(threadSamples, wxAuiPaneInfo()
		.Name("ThreadSamples")
		.Caption(wxT("Per Thread Samples"))
		.CloseButton(false)
		.Right()
		.BestSize(rightPaneWidth / 3, wxDefaultCoord)
		.PaneBorder(false)
	);

	auiFilter = new wxAuiManager(splitFilters, paneHintFlags);
	auiFilter->AddPane(filters, wxAuiPaneInfo()
		.Name(wxT("FilterProperties"))
		.CaptionVisible(false)
		.CloseButton(false)
		.Top()
		.BestSize(wxDefaultCoord, filters->GetBestHeight(wxDefaultCoord))
		.PaneBorder(false)
	);

	auiFilter->AddPane(threads, wxAuiPaneInfo()
		.Name("FilterThreads")
		.Caption(wxT("Threads"))
		.CloseButton(false)
		.Center()
		.PaneBorder(false)
	);

	aui->Update();
	auiTab1->Update();
	auiFilter->Update();
	defaultMainLayout = aui->SavePerspective();
	defaultTabLayout = auiTab1->SavePerspective();
	defaultFilterLayout = auiFilter->SavePerspective();

	// Calculate a string with the content of the AUI.
	// If we add or remove elements, the config will reset.
	contentString = defaultMainLayout + "|" + defaultTabLayout + "|" + defaultFilterLayout;

	if(config.Read("MainWinContent") == contentString) {
		if (config.Read("MainWinLayout", &str) ) {
			aui->LoadPerspective(str);
		}
		if (config.Read("MainWinBookTab1Layout", &str) ) {
			auiTab1->LoadPerspective(str);
		}
		if (config.Read("MainWinFilterLayout", &str)) {
			auiFilter->LoadPerspective(str);
		}
		mainViews->SetSelection(config.Read("MainWinMainTab", mainViews->GetSelection()));
		callViews->SetSelection(config.Read("MainWinBookTab",callViews->GetSelection()));
	}

	aui->Update();
	proclist->SetFocus();

	filters->FitColumns();

	wxStatusBar *statusBar = GetStatusBar();
	gauge = new wxGauge(statusBar, wxID_ANY, 0xFFFF, wxDefaultPosition,
						wxDefaultSize, wxGA_HORIZONTAL | wxGA_SMOOTH);

	wxRect gaugeRect;
	statusBar->GetFieldRect(1, gaugeRect);
	int margin = FromDIP(2);
	gauge->SetPosition(wxPoint(gaugeRect.x + margin, gaugeRect.y + margin));
	gauge->SetSize(wxSize(gaugeRect.width - 2 * margin, gaugeRect.height - 2 * margin));
}

WX_DECLARE_HASH_SET(wxString, wxStringHash, wxStringEqual, wxStringHashSet);

static void addSplitValues(wxStringHashSet& dest, const std::wstring& str, wchar_t sep)
{
	std::wistringstream ss(str);
	std::wstring item;
	while (std::getline(ss, item, sep))
		dest.insert(item);
}

static wxArrayString arrayFromSet( const wxStringHashSet& set )
{
	wxArrayString dest;
	dest.reserve(set.size());

	for (const auto& item : set)
	{
		if (!item.empty())
			dest.Add(item);
	}

	return dest;
}

void MainWin::buildFilterAutocomplete()
{
	wxStringHashSet procnameAutocomplete;
	wxStringHashSet moduleAutocomplete;
	wxStringHashSet sourcefileAutocomplete;

	SleepyNames names;
	if (sleepy_capture_names(capture, &names) != SLEEPY_OK)
		return;

	setProgress(L"Collecting autocomplete data...", names.functions.count);

	for (int id = 0; id < names.functions.count; id++)
	{
		const std::wstring procname = wstr(names.functions.items[id]);
		procnameAutocomplete.insert(procname);

		addSplitValues(procnameAutocomplete, procname, ':');

		updateProgress(id);
	}

	for (int id = 0; id < names.source_files.count; id++)
	{
		const std::wstring filename = wstr(names.source_files.items[id]);
		sourcefileAutocomplete.insert(filename);
		addSplitValues(sourcefileAutocomplete, filename, '\\');
	}

	for (int id = 0; id < names.modules.count; id++)
		moduleAutocomplete.insert(wstr(names.modules.items[id]));

	setProgress(L"Applying autocomplete data...");

	filters->SetPropertyAttribute("procname", wxPG_ATTR_AUTOCOMPLETE,
								  arrayFromSet(procnameAutocomplete));
	filters->SetPropertyAttribute("module", wxPG_ATTR_AUTOCOMPLETE,
								  arrayFromSet(moduleAutocomplete));
	filters->SetPropertyAttribute("sourcefile", wxPG_ATTR_AUTOCOMPLETE,
								  arrayFromSet(sourcefileAutocomplete));

	setProgress(NULL);
}

MainWin::~MainWin()
{
	delete auiFilter;
	delete auiTab1;
	delete aui;
	sleepy_capture_close(capture);
}

// the event tables connect the wxWindows events with the functions (event
// handlers) which process them. It can be also done at run-time, but for the
// simple menu events like this the static method is much simpler.
BEGIN_EVENT_TABLE(MainWin, wxFrame)
EVT_CLOSE(MainWin::OnClose)
EVT_MENU(MainWin_Quit,  MainWin::OnQuit)
EVT_MENU(MainWin_New,  MainWin::OnNew)
EVT_MENU(MainWin_Open,  MainWin::OnOpen)
EVT_MENU(MainWin_SaveAs,  MainWin::OnSaveAs)
EVT_MENU(MainWin_ExportAsCsv,  MainWin::OnExportAsCsv)
EVT_MENU(MainWin_ExportAsCallgrind,  MainWin::OnExportAsCallgrind)
EVT_MENU(MainWin_ExportAsSpeedscope, MainWin::OnExportAsSpeedscope)
EVT_MENU(MainWin_ExportAsFlamegraph, MainWin::OnExportAsFlamegraph)
EVT_MENU(MainWin_LoadMinidumpSymbols,  MainWin::OnLoadMinidumpSymbols)
EVT_MENU(MainWin_View_Back, MainWin::OnBack)
EVT_UPDATE_UI(MainWin_View_Back, MainWin::OnBackUpdate)
EVT_MENU(MainWin_View_Forward, MainWin::OnForward)
EVT_UPDATE_UI(MainWin_View_Forward, MainWin::OnForwardUpdate)
EVT_MENU(MainWin_ResetToRoot, MainWin::OnResetToRoot)
EVT_UPDATE_UI(MainWin_ResetToRoot, MainWin::OnResetToRootUpdate)
EVT_MENU(MainWin_ResetLayout, MainWin::OnResetLayout)
EVT_MENU(MainWin_ResetFilters, MainWin::OnResetFilters)
EVT_MENU(MainWin_View_Collapse_OS,  MainWin::OnCollapseOS)
EVT_MENU(MainWin_View_Stats,  MainWin::OnStats)
EVT_MENU(MainWin_Help_Documentation, MainWin::OnDocumentation)
EVT_MENU(MainWin_Help_Support, MainWin::OnSupport)
EVT_MENU(MainWin_Help_About, MainWin::OnAbout)
EVT_PG_CHANGED(MainWin_Filters, MainWin::OnFiltersChanged)
EVT_MENU_RANGE(wxID_FILE1, wxID_FILE9, MainWin::OnMRUFile)
END_EVENT_TABLE()

void MainWin::OnClose(wxCloseEvent& WXUNUSED(event))
{
	config.Write("MainWinMaximized", IsMaximized());

	assert(GetScreenRect().width > 200);

	wxString str = aui->SavePerspective();
	config.Write("MainWinLayout", str);
	config.Write("MainWinX", GetScreenRect().x);
	config.Write("MainWinY", GetScreenRect().y);
	config.Write("MainWinW", GetScreenRect().width);
	config.Write("MainWinH", GetScreenRect().height);
	config.Write("MainWinMainTab", mainViews->GetSelection());
	config.Write("MainWinBookTab",callViews->GetSelection());
	config.Write("MainWinBookTab1Layout",auiTab1->SavePerspective());
	config.Write("MainWinFilterLayout", auiFilter->SavePerspective());
	config.Write("MainWinContent",contentString);
	config.Write("MainWinCollapseOS", collapseOSCalls->IsChecked());

	wxExit();
}

void MainWin::OnQuit(wxCommandEvent& WXUNUSED(event))
{
	wxExit();
}

void MainWin::OnResetLayout(wxCommandEvent& WXUNUSED(event))
{
	aui->LoadPerspective(defaultMainLayout, false);
	auiTab1->LoadPerspective(defaultTabLayout, false);
	auiFilter->LoadPerspective(defaultFilterLayout, false);
	mainViews->SetSelection(0);
	callViews->SetSelection(0);
	auiFilter->Update();
	auiTab1->Update();
	aui->Update();
	Layout();
	Refresh();
	Update();
	proclist->SetFocus();
}

void MainWin::OnNew(wxCommandEvent& WXUNUSED(event))
{
	// Simply spawn a new instance of the executable.
	// We could alternatively create a new frame, but this is much simpler.
	TCHAR FileName[MAX_PATH];
	GetModuleFileName(NULL, FileName, MAX_PATH);
	ShellExecute(NULL, _T("open"), FileName, NULL, NULL, SW_SHOW);
}

void MainWin::OnMRUFile(wxCommandEvent& event)
{
	wxString filename = wxGetApp().getFileHistory()->GetHistoryFile(event.GetId() - wxID_FILE1);
	if (!filename.empty())
	{
		if (!wxFileExists(filename))
		{
			wxGetApp().getFileHistory()->RemoveFileFromHistory(event.GetId() - wxID_FILE1);
			return;
		}
		open(filename);
	}
}

void MainWin::OnOpen(wxCommandEvent& WXUNUSED(event))
{
	wxString filename = ProfilerGUI::PromptOpen(this);
	if (filename.empty())
		return;
	wxGetApp().getFileHistory()->AddFileToHistory(filename);
	GetMenuBar()->FindItem(MainWin_Recent)->Enable();

	open(filename);
}

void MainWin::open(const wxString& filename)
{
	SleepyCapture *opened;
	if (sleepy_capture_open(sleepyStr(filename.wc_string()), collapseOSCalls->IsChecked(),
							ShowLoadProgress, nullptr, &opened) != SLEEPY_OK)
	{
		wxLogError("%ls\n", wstr(sleepy_last_error()));
		return;
	}
	sleepy_capture_close(capture);
	capture = opened;
	SetTitle(wxString::Format("%s - %s", APPNAME, filename));

	reset();
	updateThreads();
}

void MainWin::OnSaveAs(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(this, "Save File As", wxEmptyString, "capture.sleepy",
					 _T(APPNAME) L" Profiles (*.sleepy)|*.sleepy",
					 wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		if (sleepy_capture_save_as(capture, sleepyStr(dlg.GetPath().wc_string())) != SLEEPY_OK)
		{
			wxLogError("%ls\n", wstr(sleepy_last_error()));
		}
		else
		{
			SetTitle(wxString::Format("%s - %s", APPNAME, dlg.GetPath()));
		}
	}
}

void MainWin::OnExportAsCsv(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(this, "Export File As", wxEmptyString, "capture.csv",
					 "CSV Files (*.csv)|*.csv", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		if (sleepy_capture_export_csv(capture, sleepyStr(dlg.GetPath().wc_string())) != SLEEPY_OK)
			wxLogError("%ls\n", wstr(sleepy_last_error()));
	}
}

static bool exportProgress(void *ctx, SleepyStr WXUNUSED(message), int done, int WXUNUSED(total))
{
	static_cast<wxProgressDialog *>(ctx)->Update(done);
	return true;
}

void MainWin::OnExportAsCallgrind(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(this, "Export File As", wxEmptyString, "callgrind.capture",
					 "Callgrind Files (callgrind.*)|callgrind.*",
					 wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		SleepyNames names = {};
		(void)sleepy_capture_names(capture, &names);
		wxProgressDialog progressdlg(APPNAME, "Writing callgrind file...",
			std::max(1, names.functions.count), theMainWin,
			wxPD_APP_MODAL|wxPD_AUTO_HIDE);
		if (sleepy_capture_export_callgrind(capture, sleepyStr(dlg.GetPath().wc_string()),
											exportProgress, &progressdlg) != SLEEPY_OK)
			wxLogError("%ls\n", wstr(sleepy_last_error()));
	}
}

void MainWin::OnExportAsSpeedscope(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(this, "Export File As", wxEmptyString, "capture.json",
					 "JSON Files (*.json)|*.json", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		if (sleepy_capture_export_speedscope(capture, sleepyStr(dlg.GetPath().wc_string())) != SLEEPY_OK)
			wxLogError("%ls\n", wstr(sleepy_last_error()));
	}
}

void MainWin::OnExportAsFlamegraph(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(
		this, "Export File As", wxEmptyString, "flamegraph.txt",
		"Folded Stack Files (*.txt)|*.txt",
		wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		if (sleepy_capture_export_flamegraph(capture, sleepyStr(dlg.GetPath().wc_string())) != SLEEPY_OK)
			wxLogError("%ls\n", wstr(sleepy_last_error()));
	}
}

void MainWin::OnLoadMinidumpSymbols(wxCommandEvent& WXUNUSED(event))
{
	// Open the log tab, so the user sees output from the debug engine.
	sourceAndLog->SetSelection(1);

	// Symbols loaded from the minidump persist across reloads.
	// Thus, we need to load the minidump only once
	// (as opposed to remembering whether we want to see minidump symbols).
	reload([&] { return sleepy_capture_load_minidump(capture, ShowLoadProgress, nullptr); });
}

void MainWin::OnBack(wxCommandEvent& WXUNUSED(event))
{
	historyPos--;
	inspectSymbol(history[historyPos], false);
}

void MainWin::OnBackUpdate(wxUpdateUIEvent& event)
{
	event.Enable(historyPos > 0);
}

void MainWin::OnForward(wxCommandEvent& WXUNUSED(event))
{
	historyPos++;
	inspectSymbol(history[historyPos], false);
}

void MainWin::OnForwardUpdate(wxUpdateUIEvent& event)
{
	event.Enable(historyPos+1 < history.size());
}

void MainWin::OnResetToRoot(wxCommandEvent& WXUNUSED(event))
{
	sleepy_capture_reset_root(capture);
	refresh();
}

void MainWin::OnResetToRootUpdate(wxUpdateUIEvent& event)
{
	event.Enable(sleepy_capture_root(capture, nullptr));
}

void MainWin::OnResetFilters(wxCommandEvent& WXUNUSED(event))
{
	resetFilters();
	applyFilters();
	refresh();
}

void MainWin::OnCollapseOS(wxCommandEvent& WXUNUSED(event))
{
	reload([&] { return sleepy_capture_set_collapse_os(capture, collapseOSCalls->IsChecked(), ShowLoadProgress, nullptr); });
}

void MainWin::OnStats(wxCommandEvent& WXUNUSED(event))
{
	wxDialog dlg(this, wxID_ANY, "Statistics", wxDefaultPosition, wxDefaultSize, wxRESIZE_BORDER|wxDEFAULT_DIALOG_STYLE);
	wxSizer *sizer = new wxBoxSizer(wxVERTICAL);

	SleepyStats stats = {};
	(void)sleepy_capture_statistics(capture, &stats);

	wxString string;
	string += wstr(stats.path);
	string += "\n";
	string += "\n";

	for (int i = 0; i < stats.line_count; i++)
	{
		string += wstr(stats.lines[i]);
		string += "\n";
	}

	wxTextCtrl *text = new wxTextCtrl(&dlg, wxID_ANY, string, wxDefaultPosition, wxDefaultSize,
		wxBORDER_NONE|wxTE_READONLY|wxTE_MULTILINE|wxTE_NO_VSCROLL);
	text->SetBackgroundColour(dlg.GetBackgroundColour());
	sizer->Add(text, wxSizerFlags().Expand().Proportion(1).Border(wxALL, FromDIP(10)));

	wxSizer *sizerBtns = dlg.CreateButtonSizer(wxOK);
	if ( sizerBtns )
	{
		sizer->Add(sizerBtns, wxSizerFlags().Expand().Border());
	}

	dlg.SetSizerAndFit(sizer);
	dlg.SetSize(FromDIP(wxSize(500, 200)));
	dlg.CentreOnScreen();
	dlg.ShowModal();
}

void MainWin::OnDocumentation(wxCommandEvent& WXUNUSED(event))
{
	wxLaunchDefaultBrowser(GITURL "/wiki");
}

void MainWin::OnSupport(wxCommandEvent& WXUNUSED(event))
{
	wxLaunchDefaultBrowser(GITURL "/issues");
}

void MainWin::OnAbout(wxCommandEvent& WXUNUSED(event))
{
	ProfilerGUI::ShowAboutBox();
}

void MainWin::OnFiltersChanged(wxPropertyGridEvent& WXUNUSED(event))
{
	applyFilters();
	refresh();
}

//////////////////////////////////////////////////////////////////////////

void MainWin::clear()
{
	SetTitle(wxString::Format("%s", APPNAME));
}

void MainWin::reload(const std::function<SleepyErr()>& action)
{
	std::deque<unsigned long long> previousHistory;
	previousHistory.swap(history);
	const size_t previousHistoryPos = historyPos;

	// The rows show what the capture being reloaded had.
	proclist->DeleteAllItems();
	callers->DeleteAllItems();
	callees->DeleteAllItems();
	threadSamples->reset();
	callStack->reset();
	sourceview->reset();
	historyPos = 0;

	if (action() != SLEEPY_OK)
	{
		wxLogError("%ls\n", wstr(sleepy_last_error()));
		clear();
		updateThreads();
		reset();
		return;
	}

	// The thread filter outlives the reload, but not the threads that are gone.
	updateThreads();
	std::vector<unsigned> selectedThreads = threads->getSelectedThreads();
	(void)sleepy_capture_set_threads(capture, selectedThreads.data(), (int)selectedThreads.size());
	buildFilterAutocomplete();

	// Addresses are what survives a reload.
	SleepyFunction function;
	for (size_t i = 0; i < previousHistory.size(); ++i)
	{
		if (sleepy_capture_function(capture, previousHistory[i], &function) == SLEEPY_OK)
		{
			if (i <= previousHistoryPos)
				historyPos = history.size();
			history.push_back(previousHistory[i]);
		}
	}
	if (focused && sleepy_capture_function(capture, *focused, &function) != SLEEPY_OK)
		focused.reset();
	if (!focused && !history.empty())
		focused = history[historyPos];
	if (sourceAddress && sleepy_capture_function(capture, *sourceAddress, &function) != SLEEPY_OK)
		sourceAddress = focused;
	refresh();
	if (focused && sleepy_capture_function(capture, *focused, &function) == SLEEPY_OK)
		proclist->focusSymbol(function.function_address);
}

void MainWin::showSource(unsigned long long address)
{
	SleepyFunction function;
	if (sleepy_capture_function(capture, address, &function) != SLEEPY_OK)
	{
		sourceview->reset();
		return;
	}

	if (wstr(function.name) == L"KiFastSystemCallRet")
	{
		sourceview->showFile(L"[hint KiFastSystemCallRet]", 0, std::vector<double>());
		return;
	}

	std::vector<double> linecounts;
	SleepyLines lines;
	if (sleepy_capture_lines(capture, function.source_file, &lines) == SLEEPY_OK)
		linecounts.assign(lines.samples, lines.samples + lines.count);
	sourceview->showFile(wstr(function.source_file), function.source_line, linecounts);
}

void MainWin::focusSymbol(unsigned long long address)
{
	SleepyFunction function;
	if (sleepy_capture_function(capture, address, &function) != SLEEPY_OK)
		return;
	sourceAddress = address;
	if (sourceAndLog->GetSelection() != 0)
		sourceAndLog->SetSelection(0); // Open source tab
	showSource(address);
	proclist->focusSymbol(function.function_address);
	callers->focusSymbol(function.function_address);
	callees->focusSymbol(function.function_address);
}

// Updates only the views that depend on the focused symbol; refresh() rebuilds the rest.
void MainWin::inspectSymbol(unsigned long long address, bool addtohistory/*=true*/)
{
	SleepyFunction function;
	if (sleepy_capture_function(capture, address, &function) != SLEEPY_OK)
		return;
	focused = address;
	sourceAddress = address;
	if (sourceAndLog->GetSelection() != 0)
		sourceAndLog->SetSelection(0); // Open source tab
	showSource(address);
	proclist->focusSymbol(function.function_address);
	callers->showList(address);
	callees->showList(address);
	threadSamples->showList(address);
	callStack->showCallStack(address);

	if (addtohistory)
	{
		if (history.empty())
			history.push_back(address);
		else
		if (history[historyPos] != address)
		{
			history.resize(historyPos+1);
			history.push_back(address);
			historyPos++;
		}
		assert(historyPos==history.size()-1);
	}
}

void MainWin::focusThread(unsigned tid)
{
	threads->SetFocus();
	threads->focusThread(tid);
}

void MainWin::reset()
{
	viewstate.highlighted.clear();
	history.clear();
	historyPos = 0;
	focused.reset();
	sourceAddress.reset();

	proclist->DeleteAllItems();
	callers->DeleteAllItems();
	callees->DeleteAllItems();
	threadSamples->reset();
	callStack->reset();
	sourceview->reset();

	resetFilters();
	buildFilterAutocomplete();
	applyFilters();
	refresh();
}

void MainWin::refresh()
{
	proclist->showList();
	callers->showList(focused);
	callees->showList(focused);
	threadSamples->showList(focused);
	callStack->showCallStack(focused);

	if (sourceAddress)
		showSource(*sourceAddress);
	else
		sourceview->reset();

	SleepyStats stats = {};
	(void)sleepy_capture_statistics(capture, &stats);
	GetMenuBar()->Enable(MainWin_LoadMinidumpSymbols, stats.has_minidump);
}

void MainWin::setSourcePos(const std::wstring& currentfile_, int currentline_)
{
	if(currentfile != currentfile_ || currentline != currentline_)
	{
		currentfile = currentfile_;
		currentline = currentline_;

		updateStatusBar();
	}
}

void MainWin::updateStatusBar()
{
	SetStatusText(L"Source file: " + currentfile, 0);
	SetStatusText(wxString::Format(L"Line %d", currentline), 1);
}

void MainWin::applyFilters()
{
	std::wstring filter_procname = filters->GetProperty("procname")->GetValueAsString().wc_string();
	std::wstring filter_module = filters->GetProperty("module")->GetValueAsString().wc_string();
	std::wstring filter_sourcefile =
		filters->GetProperty("sourcefile")->GetValueAsString().wc_string();

	SleepyFilters filter = {sleepyStr(filter_procname), sleepyStr(filter_module),
							sleepyStr(filter_sourcefile)};
	if (sleepy_capture_set_filters(capture, &filter) != SLEEPY_OK)
		wxLogError("%ls\n", wstr(sleepy_last_error()));
}

void MainWin::resetFilters()
{
	filters->GetProperty("procname")->SetValueFromString("");
	filters->GetProperty("module")->SetValueFromString("");
	filters->GetProperty("sourcefile")->SetValueFromString("");
	threads->clearSelectedThreads();
}

void MainWin::setFilter(const wxString &name, const wxString &value)
{
	filters->GetProperty(name)->SetValueFromString(value);
	applyFilters();
	refresh();
}

void MainWin::setRoot(unsigned long long address)
{
	if (sleepy_capture_set_root(capture, address) != SLEEPY_OK)
		wxLogError("%ls\n", wstr(sleepy_last_error()));
	refresh();
}

void MainWin::setOsFunction(const std::wstring& name, bool collapsed)
{
	reload([&] { return sleepy_capture_set_os_function(capture, sleepyStr(name), collapsed, ShowLoadProgress, nullptr); });
}

void MainWin::setOsModule(const std::wstring& name, bool collapsed)
{
	reload([&] { return sleepy_capture_set_os_module(capture, sleepyStr(name), collapsed, ShowLoadProgress, nullptr); });
}

void MainWin::setHighlight(const std::vector<unsigned long long> &addresses, bool set)
{
	for (unsigned long long address : addresses)
		set_set(viewstate.highlighted, address, set);
	proclist->updateHighlight(addresses);
	callers->updateHighlight(addresses);
	callees->updateHighlight(addresses);
	callStack->updateHighlight(addresses);
}

void MainWin::updateThreads()
{
	threads->updateList();
}

void MainWin::refreshSelectedThreads()
{
	std::vector<unsigned> newFilterThreads = threads->getSelectedThreads();
	if (sleepy_capture_set_threads(capture, newFilterThreads.data(), (int)newFilterThreads.size()) != SLEEPY_OK)
		wxLogError("%ls\n", wstr(sleepy_last_error()));
	refresh();
}

void MainWin::setProgress(const wchar_t *text, int max)
{
	if (text)
	{

		gauge->Show();

		SetStatusText(text, 0);
		SetStatusText("", 1);
		if (max)
		{
			gauge->SetValue(0);
			gauge->SetRange(max);
		}
		else
			gauge->Pulse();
	}
	else
	{
		gauge->Hide();

		updateStatusBar();
	}
}

void MainWin::updateProgress(int pos)
{
	gauge->SetValue(pos);
}
