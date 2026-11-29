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
#include "database.h"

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
#include "../utils/except.h"
#include "appinfo.h"
#include "version.h"
#include "logview.h"
#include "proclist.h"
#include "profilergui.h"
#include "sourceview.h"
#include "threadsview.h"
#include <cmath>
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
				 const std::wstring& profilepath,
				 Database *database)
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
	this->profilepath = profilepath;
	this->database = database;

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
	menuFile->Append(MainWin_LoadMinidumpSymbols,_T("Load symbols from &minidump"), _T("Loads symbols for modules recorded in the minidump included with this capture."))
		->Enable(database->has_minidump);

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
	proclist = new ProcList(mainViews, true, database, "FunctionsList");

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

	callers  = new ProcList(splitWindow, false, database, "CallersList");
	callees  = new ProcList(splitWindow, false, database, "CalleesList");
	threadSamples = new ThreadSamplesView(splitWindow, database);
	callStack = new CallstackView(callViews, database);

	// Set up the filters (search) view
	filters = new wxPropertyGrid(splitFilters, MainWin_Filters);

	filters->Append( new wxPropertyCategory("Main") );

	filters->Append( new wxStringProperty( "Function Name", "procname", "" ) );
	filters->Append( new wxStringProperty( "Module", "module", "" ) );
	filters->Append( new wxStringProperty( "Source File", "sourcefile", "" ) );

	threads = new ThreadsView(splitFilters, database);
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

	setProgress(L"Collecting autocomplete data...", database->getSymbolCount());

	for (Database::Symbol::ID id = 0; id < database->getSymbolCount(); id++)
	{
		const Database::Symbol *symbol = database->getSymbol(id);
		procnameAutocomplete.insert(symbol->procname);

		addSplitValues(procnameAutocomplete, symbol->procname, ':');

		updateProgress(id);
	}

	for (Database::FileID id = 0; id < database->getFileCount(); id++)
	{
		const std::wstring &filename = database->getFileName(id);
		sourcefileAutocomplete.insert(filename);
		addSplitValues(sourcefileAutocomplete, filename, '\\');
	}

	for (Database::ModuleID id = 0; id < database->getModuleCount(); id++)
		moduleAutocomplete.insert(database->getModuleName(id));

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
	delete database;
	delete auiFilter;
	delete auiTab1;
	delete aui;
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
	try
	{
		database->loadFromPath(filename.wc_string(), collapseOSCalls->IsChecked(), false);
		profilepath = filename.wc_string();

		SetTitle(wxString::Format("%s - %s", APPNAME, filename));
	}
	catch (SleepyException &e)
	{
		wxLogError("%ls\n", e.wwhat());
		clear();
	}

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
		if (!CopyFile(profilepath.c_str(), dlg.GetPath().wc_str(), FALSE))
		{
			wxLogSysError("Could not save profile data.\n");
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
		wxFileOutputStream file(dlg.GetPath());
		if (!file.IsOk())
		{
			wxLogSysError("Could not export profile data.\n");
			return;
		}
		wxTextOutputStream txt(file);
		txt << L"Name,";
		txt << L"Exclusive secs,";
		txt << L"Inclusive secs,";
		txt << L"% Exclusive,";
		txt << L"% Inclusive,";
		txt << L"Module,";
		txt << L"Source File,";
		txt << L"Source Line\n";
		double totalCount = database->getMainList().totalcount;
		for (const Database::Item &item : database->getMainList().items)
		{
			writeQuote(txt, item.symbol->procname, '"'); txt << ",";
			txt << item.exclusive << ",";
			txt << item.inclusive << ",";
			txt << (totalCount > 0 ? item.exclusive * 100.0 / totalCount : 0.0) << ",";
			txt << (totalCount > 0 ? item.inclusive * 100.0 / totalCount : 0.0) << ",";
			writeQuote(txt, database->getModuleName(item.symbol->module), '"'); txt << ",";
			writeQuote(txt, database->getFileName(item.symbol->sourcefile), '"'); txt << ",";
			txt << database->getAddrInfo(item.symbol->address)->sourceline << "\n";
		}
	}
}

void MainWin::OnExportAsCallgrind(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(this, "Export File As", wxEmptyString, "callgrind.capture",
					 "Callgrind Files (callgrind.*)|callgrind.*",
					 wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		wxFileOutputStream file(dlg.GetPath());
		if (!file.IsOk())
			{ wxLogSysError("Could not export profile data.\n"); return; }

		wxProgressDialog progressdlg(APPNAME, "Writing callgrind file...",
			std::max(1, static_cast<int>(database->getSymbolCount())), theMainWin,
			wxPD_APP_MODAL|wxPD_AUTO_HIDE);

		// Prepare a set of symbols that are skipped (either due to filtering or collapsing)
		std::unordered_set<const Database::Symbol*> skippedSymbols;
		const bool skipCollapse = collapseOSCalls->IsChecked(), skipFilter = !viewstate.filtered.empty();
		if (skipCollapse || skipFilter)
			for (Database::Symbol::ID n=0;n<database->getSymbolCount();n++)
			{
				const Database::Symbol *symbol = database->getSymbol(n);
				bool isSkipped = (skipCollapse && (symbol->isCollapseFunction || symbol->isCollapseModule))
				              || (skipFilter   && set_get(viewstate.filtered, symbol->address));
				if (isSkipped) skippedSymbols.insert(symbol);
			}
		const bool skipAny = !skippedSymbols.empty();
		const Database::Symbol* currentRoot = database->getRoot();

		wxTextOutputStream txt(file, wxEOL_UNIX);
		txt << "# callgrind format\n";
		txt << "event: t : Microseconds Spent Total\n";
		txt << "event: ps : Microseconds Spent Per Second\n";
		txt << "events: t ps\n";

		double statsDuration = 1.f;
		for (const auto & stat : database->stats)
		{
			if (stat.find(_T("Filename: ")) == 0) txt << "cmd: "  << (stat.c_str() + 8+2) << "\n";
			if (stat.find(_T("Date: "    )) == 0) txt << "desc: " << (stat.c_str() + 4+2) << "\n";
			if (stat.find(_T("Duration: ")) == 0) std::wistringstream(stat.c_str() + 8+2) >> statsDuration;
		}

		// The included stacks of each symbol, in one pass: asking for them symbol by symbol
		// rescanned every stack each time and took a minute on large captures (R64).
		std::vector<std::vector<const Database::CallStack*>> stacksBySymbol(database->getSymbolCount());
		{
			std::vector<bool> seen(database->getSymbolCount());
			for (const Database::CallStack* callstack : database->getIncludedCallstacks())
			{
				for (const Database::Symbol* s : callstack->symbols)
					if (!seen[s->id])
					{
						seen[s->id] = true;
						stacksBySymbol[s->id].push_back(callstack);
					}
				for (const Database::Symbol* s : callstack->symbols)
					seen[s->id] = false;
			}
		}

		typedef std::pair<unsigned, const Database::Symbol*> LineChildPair;
		std::map<std::wstring, size_t> mapOb, mapFl, mapFn;
		std::map<unsigned, double> selfCostLines;
		std::map<LineChildPair, double> childCost_SampleCounts;
		std::map<LineChildPair, unsigned> childCost_CallCounts;
		for (Database::Symbol::ID n=0;n<database->getSymbolCount();n++)
		{
			progressdlg.Update(n);
			const Database::Symbol *symbol = database->getSymbol(n);
			const bool symbolSkipped = (skipAny && set_get(skippedSymbols, symbol));

			selfCostLines.clear();
			childCost_SampleCounts.clear();
			childCost_CallCounts.clear();
			for (const Database::CallStack* callstack : stacksBySymbol[n])
			{
				for (size_t i=0, callstackCount=callstack->addresses.size(), callstackTop=callstackCount-1; i<callstackCount; i++)
				{
					const Database::AddrInfo* addrinfo = database->getAddrInfo(callstack->addresses[i]);
					if (addrinfo->symbol == currentRoot) callstackCount = i + 1; // Stop handling the callstack after the root
					if (addrinfo->symbol != symbol) continue; // We are only interested in the current symbol
					if (symbolSkipped)
					{
						// Continue on this call if on the top of the callstack or if the caller is skipped as well
						if (i == callstackTop) continue;
						if (set_get(skippedSymbols, database->getAddrInfo(callstack->addresses[i + 1])->symbol)) continue;
					}
					const Database::AddrInfo* callee = (i ? database->getAddrInfo(callstack->addresses[i - 1]) : NULL);
					if (!callee || (symbolSkipped && set_get(skippedSymbols, callee->symbol)))
					{
						// If at the bottom of stack or both caller and callee are getting skipped, output as self cost
						selfCostLines[addrinfo->sourceline] += database->getFilteredSampleCount(callstack->samples);
					}
					else if (i < callstackTop || callee->symbol != symbol) // Ignore root recursion
					{
						const LineChildPair key(addrinfo->sourceline, callee->symbol);
						childCost_SampleCounts[key] += database->getFilteredSampleCount(callstack->samples);
						childCost_CallCounts[key]++;
					}
				}
			}

			// Don't write this symbol if there is no sample or childcall associated with it (filtered)
			if (selfCostLines.empty() && childCost_SampleCounts.empty()) continue;

			struct CallgrindHelper // Inline helper functions for writing callgrind output files
			{
				static __forceinline std::wstring ConvertFilename(std::wstring str)
				{
					// Convert \ path separators to / for QCachegrind
					std::replace(str.begin(), str.end(), '\\', '/');
					return str;
				}
				static __forceinline void WriteName(wxTextOutputStream& txt, std::map<std::wstring, size_t>& map, const char* key, const std::wstring& str, bool isFilename = false)
				{
					// If string was already seen before, just output the index, otherwise add a new entry to the ID mapping table
					auto it = map.find(str);
					if(it == map.end())
					{
						txt << key << "=(";
						txt.Write64(map[str] = 1 + map.size());
						txt << ") " << (isFilename ? ConvertFilename(str) : str) << "\n";
					}
					else
					{
						txt << key << "=(";
						txt.Write64(it->second);
						txt << ")" << "\n";
					}
				}
				static __forceinline void WriteEvents(wxTextOutputStream& txt, unsigned sourceline, double count, double statsDuration)
				{
					txt << sourceline << " "; // Source code line number
					txt.Write64(count*1000000.0+0.499999999); // Microseconds Spent Total
					txt << " ";
					txt.Write64(statsDuration > 0 ? count*1000000.0/statsDuration+0.499999999 : 0); // Microseconds Spent Per Second
					txt << "\n";
				}
			};

			txt << "\n";
			CallgrindHelper::WriteName(txt, mapOb, "ob", database->getModuleName(symbol->module));
			CallgrindHelper::WriteName(txt, mapFl, "fl", database->getFileName(symbol->sourcefile), true);
			CallgrindHelper::WriteName(txt, mapFn, "fn", symbol->procname);

			for (const auto &pair : selfCostLines)
				CallgrindHelper::WriteEvents(txt, pair.first, pair.second, statsDuration);

			for (const auto &childcall_samplecount : childCost_SampleCounts)
			{
				const LineChildPair& key = childcall_samplecount.first;
				CallgrindHelper::WriteName(txt, mapOb, "cob", database->getModuleName(key.second->module));
				CallgrindHelper::WriteName(txt, mapFl, "cfl", database->getFileName(key.second->sourcefile), true);
				CallgrindHelper::WriteName(txt, mapFn, "cfn", key.second->procname);
				txt << "calls=" << childCost_CallCounts[key] << " " << database->getAddrInfo(key.second->address)->sourceline << "\n";
				CallgrindHelper::WriteEvents(txt, key.first, childcall_samplecount.second, statsDuration);
			}
		}
	}
}

static inline std::string pad(int indent)
{
	return std::string(indent * 4, ' ');
}

static void writeJsonString(wxTextOutputStream& stream, const std::wstring& value)
{
	stream << '"';
	for (wchar_t c : value)
	{
		if (c == L'\\' || c == L'"')
			stream << L'\\' << c;
		else if (c < 0x20)
			stream << wxString::Format(L"\\u%04X", static_cast<unsigned>(c));
		else
			stream << c;
	}
	stream << '"';
}

void MainWin::OnExportAsSpeedscope(wxCommandEvent& WXUNUSED(event))
{
	wxFileDialog dlg(this, "Export File As", wxEmptyString, "capture.json",
					 "JSON Files (*.json)|*.json", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
	if (dlg.ShowModal() != wxID_CANCEL)
	{
		wxFileOutputStream file(dlg.GetPath());
		if (!file.IsOk())
		{
			wxLogSysError("Could not export profile data.\n");
			return;
		}
		int indent = 0;
		wxTextOutputStream txt(file);
		txt << "{\n";
		indent++;
		txt << pad(indent)
			<< "\"$schema\": \"https://www.speedscope.app/file-format-schema.json\",\n";
		txt << pad(indent) << "\"name\": ";
		writeJsonString(txt, database->filename);
		txt << ",\n";
		txt << pad(indent) << "\"exporter\": \"" << APPNAME << "@" << VERSION << "\",\n";
		txt << pad(indent) << "\"shared\": {\n";
		indent++;
		txt << pad(indent) << "\"frames\": [\n";
		indent++;
		auto& list = database->getMainList();
		bool firstItem = true;
		for (const Database::Item& item : list.items)
		{
			if (firstItem)
				firstItem = false;
			else
				txt << ",\n";
			auto *addrInfo = database->getAddrInfo(item.symbol->address);
			txt << pad(indent) << "{\n";
			indent++;
			txt << pad(indent) << "\"name\": ";
			writeJsonString(txt, item.symbol->procname);
			txt << ",\n";
			txt << pad(indent) << "\"file\": ";
			writeJsonString(txt, database->getFileName(item.symbol->sourcefile));
			txt << ",\n";
			txt << pad(indent) << "\"line\": " << addrInfo->sourceline << "\n";
			indent--;
			txt << pad(indent) << "}"; // end of frame
		}
		txt << "\n";
		indent--;
		txt << pad(indent) << "]\n"; // end of frames
		indent--;
		txt << pad(indent) << "},\n"; // end of shared
		txt << pad(indent) << "\"profiles\": [\n";
		indent++;
		txt << pad(indent) << "{\n";
		indent++;
		txt << pad(indent) << "\"type\": \"sampled\",\n";
		txt << pad(indent) << "\"name\": ";
		writeJsonString(txt, database->filename);
		txt << ",\n";
		txt << pad(indent) << "\"unit\": \"seconds\",\n";
		txt << pad(indent) << "\"startValue\": 0,\n";
		txt << pad(indent) << "\"endValue\": " << database->duration << ",\n";
		txt << pad(indent) << "\"samples\": [\n";
		indent++;
		bool firstCstk = true;
		auto includedCallstacks = database->getIncludedCallstacks();
		for (const auto *callstack : includedCallstacks)
		{
			if (firstCstk)
				firstCstk = false;
			else
				txt << ",\n";
			txt << pad(indent) << "[\n";
			indent++;
			// With a root set, the stack ends at the root, as it does in the views.
			size_t top = callstack->symbols.size();
			if (const Database::Symbol *root = database->getRoot())
				for (size_t i = 0; i < callstack->symbols.size(); ++i)
					if (callstack->symbols[i] == root)
					{
						top = i + 1;
						break;
					}
			bool firstSym = true;
			// Speedscope orders a sample from the root to the leaf, whereas
			// callstack.symbols starts at the leaf.
			for (size_t i = top; i-- > 0;)
			{
				if (firstSym)
					firstSym = false;
				else
					txt << ",\n";
				txt << pad(indent) << callstack->symbols[i]->id;
			}
			txt << "\n";
			indent--;
			txt << pad(indent) << "]"; // end of sample
		}
		txt << "\n";
		indent--;
		txt << pad(indent) << "],\n"; // end of samples
		txt << pad(indent) << "\"weights\": [\n";
		indent++;
		firstCstk = true;
		for (const auto *callstack : includedCallstacks)
		{
			if (firstCstk)
				firstCstk = false;
			else
				txt << ",\n";
			txt << pad(indent) << database->getFilteredSampleCount(callstack->samples);
		}
		txt << "\n";
		indent--;
		txt << pad(indent) << "]\n"; // end of weights
		indent--;
		txt << pad(indent) << "}\n"; // end of profile
		indent--;
		txt << pad(indent) << "]\n"; // end of profiles
		indent--;
		txt << pad(indent) << "}\n"; // end of file
		txt.Flush();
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
		wxFileOutputStream file(dlg.GetPath());
		if (!file.IsOk())
		{
			wxLogSysError("Could not export profile data.\n");
			return;
		}
		std::map<std::wstring, double> foldedStacks;

		// Folded stack format:
		// root;mid;leaf count
		// The stack is bottom-to-top, semicolon-separated, with an integer
		// weight.  A sample count is a duration in seconds, written here in
		// milliseconds, since the Firefox Profiler creates a sample per unit.
		for (const auto *callstack : database->getIncludedCallstacks())
		{
			double count = database->getFilteredSampleCount(callstack->samples);
			if (count <= 0.0 || callstack->symbols.empty())
				continue;

			// With a root set, the stack ends at the root, as it does in the views.
			size_t top = callstack->symbols.size();
			if (const Database::Symbol *root = database->getRoot())
				for (size_t i = 0; i < callstack->symbols.size(); ++i)
					if (callstack->symbols[i] == root)
					{
						top = i + 1;
						break;
					}

			std::wstring folded;
			for (size_t i = top; i-- > 0;)
			{
				if (!folded.empty())
					folded += L';';

				std::wstring name = callstack->symbols[i]->procname;
				for (auto& c : name)
				{
					if (c == L';')
						c = L':';
					else if (c == L'\n' || c == L'\r')
						c = L' ';
				}
				folded += name;

				if (i == 0)
					break;
			}

			foldedStacks[folded] += count;
		}

		// flamegraph.pl strips only \n, so no CRLF.
		wxTextOutputStream txt(file, wxEOL_UNIX);

		// Round the running total rather than each stack, so the exported total matches the
		// views: /cpuonly weights are fractions of a sample, and rounding each stack on its
		// own lost every one under half a millisecond.
		double exactTotal = 0;
		long long exportedTotal = 0;
		for (const auto& entry : foldedStacks)
		{
			exactTotal += entry.second * 1000.0;
			long long exportedCount = std::llround(exactTotal) - exportedTotal;
			if (exportedCount <= 0)
				continue;
			exportedTotal += exportedCount;

			txt << entry.first << " " << exportedCount << "\n";
		}

		txt.Flush();
		if (!file.IsOk())
			wxLogSysError("Could not export profile data.\n");
	}
}

void MainWin::OnLoadMinidumpSymbols(wxCommandEvent& WXUNUSED(event))
{
	// Open the log tab, so the user sees output from the debug engine.
	sourceAndLog->SetSelection(1);

	// Symbols loaded from the minidump persist across reload calls.
	// Thus, we need to call reload with loadMinidump==true only once
	// (as opposed to remembering whether we want to see minidump symbols).
	reload(true);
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
	database->setRoot(NULL);
	refresh();
}

void MainWin::OnResetToRootUpdate(wxUpdateUIEvent& event)
{
	event.Enable(database->getRoot() != NULL);
}

void MainWin::OnResetFilters(wxCommandEvent& WXUNUSED(event))
{
	resetFilters();
	applyFilters();
	refresh();
}

void MainWin::OnCollapseOS(wxCommandEvent& WXUNUSED(event))
{
	reload();
}

void MainWin::OnStats(wxCommandEvent& WXUNUSED(event))
{
	wxDialog dlg(this, wxID_ANY, "Statistics", wxDefaultPosition, wxDefaultSize, wxRESIZE_BORDER|wxDEFAULT_DIALOG_STYLE);
	wxSizer *sizer = new wxBoxSizer(wxVERTICAL);

	wxString string;
	string += database->getProfilePath();
	string += "\n";
	string += "\n";

	for (const auto & stat : database->stats)
	{
		string += stat;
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
	database->clear();
	SetTitle(wxString::Format("%s", APPNAME));
}

void MainWin::reload(bool loadMinidump/*=false*/)
{
	std::optional<Database::Address> rootAddress;
	if (const auto *root = database->getRoot())
		rootAddress = root->address;
	std::deque<Database::Address> previousHistory;
	previousHistory.swap(history);
	const size_t previousHistoryPos = historyPos;

	// The rows point into the database being replaced.
	proclist->DeleteAllItems();
	callers->DeleteAllItems();
	callees->DeleteAllItems();
	threadSamples->reset();
	callStack->reset();
	sourceview->reset();
	historyPos = 0;

	try
	{
		database->reload(collapseOSCalls->IsChecked(), loadMinidump);
	}
	catch (SleepyException &e)
	{
		wxLogError("%ls\n", e.wwhat());
		clear();
		updateThreads();
		reset();
		return;
	}

	if (rootAddress)
		if (const auto *root = database->findAddrInfo(*rootAddress))
			database->setRoot(root->symbol);
	updateThreads();
	database->setFilterThreads(threads->getSelectedThreads());
	symbolsChanged();
	for (size_t i = 0; i < previousHistory.size(); ++i)
	{
		if (database->findAddrInfo(previousHistory[i]))
		{
			if (i <= previousHistoryPos)
				historyPos = history.size();
			history.push_back(previousHistory[i]);
		}
	}
	if (focused && !database->findAddrInfo(*focused))
		focused.reset();
	if (!focused && !history.empty())
		focused = history[historyPos];
	if (sourceAddress && !database->findAddrInfo(*sourceAddress))
		sourceAddress = focused;
	refresh();
	if (focused)
		proclist->focusSymbol(database->getAddrInfo(*focused)->symbol);
}

void MainWin::showSource( const Database::AddrInfo *addrinfo )
{
	const Database::Symbol *symbol = addrinfo->symbol;
	std::vector<double> linecounts = database->getLineCounts(symbol->sourcefile);

	if (symbol->procname == L"KiFastSystemCallRet")
		sourceview->showFile(L"[hint KiFastSystemCallRet]", 0, std::vector<double>());
	else
		sourceview->showFile(database->getFileName(symbol->sourcefile), addrinfo->sourceline, linecounts);
}

void MainWin::focusSymbol(Database::Address address)
{
	const Database::AddrInfo *addrinfo = database->getAddrInfo(address);
	const Database::Symbol *symbol = addrinfo->symbol;
	sourceAddress = address;
	if (sourceAndLog->GetSelection() != 0)
		sourceAndLog->SetSelection(0); // Open source tab
	showSource(addrinfo);
	proclist->focusSymbol(symbol);
	callers->focusSymbol(symbol);
	callees->focusSymbol(symbol);
}

// Updates only the views that depend on the focused symbol; refresh() rebuilds the rest.
void MainWin::inspectSymbol(Database::Address address, bool addtohistory/*=true*/)
{
	const Database::AddrInfo *addrinfo = database->getAddrInfo(address);
	const Database::Symbol *symbol = addrinfo->symbol;
	focused = address;
	sourceAddress = address;
	if (sourceAndLog->GetSelection() != 0)
		sourceAndLog->SetSelection(0); // Open source tab
	showSource(addrinfo);
	proclist->focusSymbol(symbol);
	callers->showList(database->getCallers(symbol));
	callees->showList(database->getCallees(symbol));
	threadSamples->showList(database->getSymbolSamples(symbol));
	callStack->showCallStack(symbol);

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

void MainWin::focusThread(Database::ThreadID tid)
{
	threads->SetFocus();
	threads->focusThread(tid);
}

void MainWin::reset()
{
	viewstate.highlighted.clear();
	viewstate.filtered.clear();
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
	symbolsChanged();
	refresh();
}

void MainWin::symbolsChanged()
{
	buildFilterAutocomplete();
	applyFilters();
}

void MainWin::refresh()
{
	const Database::AddrInfo *addrinfo = focused ? database->findAddrInfo(*focused) : nullptr;
	const Database::Symbol *symbol = addrinfo ? addrinfo->symbol : nullptr;
	proclist->showList(database->getMainList());
	callers->showList(database->getCallers(symbol));
	callees->showList(database->getCallees(symbol));
	threadSamples->showList(database->getSymbolSamples(symbol));
	callStack->showCallStack(symbol);

	const Database::AddrInfo *source = sourceAddress ? database->findAddrInfo(*sourceAddress) : nullptr;
	if (source)
		showSource(source);
	else
		sourceview->reset();

	GetMenuBar()->Enable(MainWin_LoadMinidumpSymbols, database->has_minidump);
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

	for (Database::Symbol::ID id = 0; id < database->getSymbolCount(); id++)
	{
		const Database::Symbol *symbol = database->getSymbol(id);

		// TODO: Filter module and file names only once
		bool filtered =
			( !filter_procname  .empty() &&                         symbol->procname   .find(filter_procname  ) == std::wstring::npos ) ||
			( !filter_module    .empty() && database->getModuleName(symbol->module    ).find(filter_module    ) == std::wstring::npos ) ||
			( !filter_sourcefile.empty() && database->getFileName  (symbol->sourcefile).find(filter_sourcefile) == std::wstring::npos );

		set_set(viewstate.filtered, symbol->address, filtered);
	}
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

void MainWin::setHighlight(const std::vector<Database::Address> &addresses, bool set)
{
	for (Database::Address address : addresses)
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
	std::vector<Database::ThreadID> newFilterThreads = threads->getSelectedThreads();
	database->setFilterThreads(newFilterThreads);
	symbolsChanged();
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
