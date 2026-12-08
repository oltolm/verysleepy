/*=====================================================================
profilergui.cpp
---------------
File created by ClassTemplate on Sun Mar 13 18:16:34 2005

Copyright (C) Nicholas Chapman
Copyright (C) 2015 Ashod Nakashian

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
#include "profilergui.h"
#include <wx/checkbox.h>
#include <wx/cmdline.h>
#include <wx/image.h>
#include <wx/textctrl.h>
#include <wx/mstream.h>
#include <wx/apptrait.h>
#include <wx/msgdlg.h>
#include <memory>

#include "threadpicker.h"
#include "capturewin.h"
#include "mainwin.h"
#include "persistentlistctrl.h"
#include <wx/progdlg.h>
#include <wx/stdpaths.h>
#include <wx/filedlg.h>
#include <wx/timer.h>
#include <wx/log.h>
#include <wx/msgout.h>
#include <atomic>
#include "aboutdlg.h"
#include "../utils/except.h"
#include "appinfo.h"
#include <limits>

static const wxCmdLineEntryDesc g_cmdLineDesc[] =
{
	{ wxCMD_LINE_SWITCH, "h", "", "Displays help on the command line parameters.",          wxCMD_LINE_VAL_NONE, wxCMD_LINE_OPTION_HELP },
	{ wxCMD_LINE_SWITCH, "?", "", "",                                                       wxCMD_LINE_VAL_NONE, wxCMD_LINE_OPTION_HELP | wxCMD_LINE_HIDDEN },
	{ wxCMD_LINE_OPTION, "r", "", "Runs an executable and profiles it.",                    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "a", "", "Attaches to a process (by its PID) and profiles it.",    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "i", "", "Loads an existing profile from a file.",                 wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "o", "", "Saves the captured profile to the given file.",          wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "d", "", "Waits N seconds before beginning capture.",              wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_OPTION, "t", "", "Stops capturing automatically after N seconds time.",    wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_SWITCH, "q", "", "Quiet mode (no error messages will be shown).",          wxCMD_LINE_VAL_NONE, 0 },
	{wxCMD_LINE_SWITCH, "", "wine", "Use Wine DbgHelp.", wxCMD_LINE_VAL_NONE, 0 },
	{wxCMD_LINE_SWITCH, "", "mingw", "Use Dr. MinGW DbgHelp.", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "mt", "", "When attaching a process, profiles only main thread.",  wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "mbt", "", "When attaching a process, profiles only most busy thread.",    wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_OPTION, "thread", "", "Profiles the specified thread(s) in the process, multiple threads must be in a comma-delimited list without spaces (See /a for specifying the process ID). Examples: `/thread:2124` or `/thread:8086,24601,42`",    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },

	{ wxCMD_LINE_OPTION, "minidump", "", "capture a minidump after N seconds time.",        wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_OPTION, "samplerate", "", "set the sample rate speed",                     wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_SWITCH, "cpuonly", "", "Counts only CPU time: weights each sample by how long the thread ran.", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_OPTION, "symsearchpath", "", "Specify the symbol search path.",            wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "symcachedir", "", "Specify the directory to use for the symbol cache.", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_SWITCH, "usesymserver", "", "Use a symbol server.",                        wxCMD_LINE_VAL_NONE, wxCMD_LINE_SWITCH_NEGATABLE },
	{ wxCMD_LINE_OPTION, "symserver", "", "Specify the symbol server path/URL.",            wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },

	{ wxCMD_LINE_PARAM, NULL, NULL, "Loads an existing profile from a file.",               wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL},

	wxCMD_LINE_DESC_END
};

wxIcon sleepy_icon;
std::wstring cmdline_load, cmdline_save, cmdline_run, cmdline_attach;
long cmdline_delay = 0;
long cmdline_timeout = -1;  // -1 means profile until cancelled
std::vector<unsigned> cmdline_thread_ids;
GuiPrefs guiPrefs;
#ifdef SLEEPY_CONSOLE
// wxGUIAppTraits probes for stderr by attaching to the parent console. The
// console build is already attached, so that probe fails and wxWidgets uses
// dialogs instead. Install console output before wxConfig is constructed: it
// can log during static initialization, before the application exists.
struct ConsoleOutputInitializer
{
	ConsoleOutputInitializer()
	{
		delete wxMessageOutput::Set(new wxMessageOutputStderr);
		delete wxLog::SetActiveTarget(new wxLogStderr);
	}
} consoleOutputInitializer;
#endif
wxConfig config(_T(APPNAME), _T(VENDOR));

// Set while a capture runs from the GUI: the log dialog would collect dbghelp's chatter.
static std::atomic<bool> dropInfo(false);

// May run on any thread; wxLog takes messages from other threads.
static void coreLogSink(void *, int level, SleepyStr message)
{
	switch (level)
	{
	case SLEEPY_LOG_ERROR:
		wxLogError(L"%ls", message.chars);
		break;
	case SLEEPY_LOG_WARNING:
		wxLogWarning(L"%ls", message.chars);
		break;
	default:
		if (!dropInfo)
			wxLogMessage(L"%ls", message.chars);
		break;
	}
}

// The worker thread's notification: wake the capture loop.
static void sessionNotify(void *)
{
	wxTheApp->CallAfter([] {});
}

bool ApplyPrefs()
{
	static bool initialized = false;

	std::wstring symSearchPath = guiPrefs.symSearchPath.GetValue();
	std::wstring symServer = guiPrefs.symServer.GetValue();
	std::wstring symCacheDir = guiPrefs.symCacheDir.GetValue();
	SleepySettings settings = {};
	settings.symbol_search_path = sleepyStr(symSearchPath);
	settings.symbol_server = sleepyStr(symServer);
	settings.symbol_cache_dir = sleepyStr(symCacheDir);
	settings.use_symbol_server = guiPrefs.useSymServer.GetValue();
	settings.use_wine = guiPrefs.useMingwSwitch ? false : guiPrefs.useWineSwitch ? true : guiPrefs.useWinePref;
	settings.cpu_only = guiPrefs.cpuOnly;
	settings.save_minidump_s = guiPrefs.saveMinidump.GetValue();
	settings.throttle = guiPrefs.throttle.GetValue();
	settings.attach_mode = guiPrefs.attachMode;

	if ((initialized ? sleepy_set_settings(&settings) : sleepy_init(&settings)) != SLEEPY_OK)
	{
		wxLogError("%ls\n", sleepy_last_error().chars);
		return false;
	}
	initialized = true;
	return true;
}

ProfilerGUI::ProfilerGUI()
{
	sleepy_set_log(coreLogSink, nullptr);
	initialized = false;
	captureWin = NULL;
}


wxIMPLEMENT_APP(ProfilerGUI);

class ProfilerAppTraits : public wxGUIAppTraits
{
	virtual void SetLocale()
	{
		// wxWidgets, Y U futz with locale? Why?!
		// leave it alone dammit!
	}
};

wxAppTraits *ProfilerGUI::CreateTraits()
{
	return new ProfilerAppTraits;
}

void ProfilerGUI::ShowAboutBox()
{
	AboutDlg dlg;
	dlg.ShowModal();
}

wxString ProfilerGUI::PromptOpen(wxWindow *parent)
{
	wxFileDialog dlg(parent, "Open File", "", "", _T(APPNAME) L" Profiles (*.sleepy)|*.sleepy",
		wxFD_OPEN);
	if (dlg.ShowModal() != wxID_CANCEL)
		return dlg.GetPath();
	else
		return wxEmptyString;
}

/// Runs a capture while the capture window is up. Returns the finished session, or null
/// when the user aborted or the capture failed after sampling began. Throws if it failed
/// before that (the target did not start, the process or a thread is gone, ...).
SleepySession *ProfilerGUI::Profile(const SleepyLaunchOptions *launch,
									const SleepyAttachOptions *attach)
{
	const bool from_cmdline = !cmdline_run.empty() || !cmdline_attach.empty();

	// Create the window before we create the process, so we don't steal focus from it.
	captureWin->BeginSession((launch ? launch->delay_s : attach->delay_s) > 0);
	captureWin->Show();

	SleepySession *session = nullptr;
	dropInfo = !from_cmdline;
	SleepyErr err = launch ? sleepy_session_launch(launch, sessionNotify, nullptr, &session)
						   : sleepy_session_attach(attach, sessionNotify, nullptr, &session);
	if (err != SLEEPY_OK)
	{
		dropInfo = false;
		captureWin->Hide();
		throw SleepyException(wstr(sleepy_last_error()));
	}

	class : public wxTimer
	{
	public:
		bool fired;
		void Notify() { fired = true; }
	} timer;
	timer.fired = false;
	timer.Start(100);

	std::unique_ptr<wxProgressDialog> saving;
	SleepyStatus status;
	bool sampled = false;

	while (true)
	{
		wxYieldIfNeeded();

		sleepy_session_status(session, &status);
		if (status.state == SLEEPY_SAMPLING)
			sampled = true;
		if (status.state == SLEEPY_DONE || status.state == SLEEPY_FAILED ||
			status.state == SLEEPY_CANCELLED)
			break;

		// Stopped by the user or at the time limit: the capture is being written.
		if (status.state == SLEEPY_SAVING)
		{
			captureWin->Hide();
			if (!saving)
				saving.reset(new wxProgressDialog(APPNAME, "Waiting for symbol query to start...",
					1000, NULL, wxPD_APP_MODAL | wxPD_AUTO_HIDE | wxPD_CAN_ABORT));
		}

		if (timer.fired)
		{
			timer.fired = false;

			if (saving)
			{
				if (!saving->Update(std::max(status.progress_permille, 0), wstr(status.text)))
					sleepy_session_cancel(session);
			}
			else
			{
				std::wstring text = wstr(status.text);
				int timeout = status.time_limit_s;

				if (text.empty())
				{
					if (status.state == SLEEPY_STARTING)
						text = L"Waiting...";
					else if (timeout == -1)
						text = wxString::Format(L"%i samples, %.1fs elapsed, %i threads running",
												status.samples, status.elapsed_s, status.threads_running);
					else
						text = wxString::Format(L"%i samples, %.1fs/%ds elapsed, %i threads running",
												status.samples, status.elapsed_s, timeout,
												status.threads_running);
				}

				double progress = timeout == -1 || status.state == SLEEPY_STARTING
									  ? std::numeric_limits<double>::quiet_NaN()
									  : (status.elapsed_s / timeout);
				captureWin->UpdateProgress(text, progress);
			}
		}

		sleepy_session_pause(session, captureWin->Paused());
		if (captureWin->Skipped())
			sleepy_session_skip_delay(session);
		if (status.state != SLEEPY_STARTING)
			captureWin->HideSkip();
		if (captureWin->Cancelled())
		{
			sleepy_session_cancel(session);
			captureWin->Hide();
		}
		else if (captureWin->Stopped())
		{
			sleepy_session_stop(session);
			captureWin->Hide();
		}

		WaitMessage(); // in lieu of a wxWaitForEvent
	}

	timer.Stop();
	saving.reset();
	captureWin->Hide();
	dropInfo = false;
	wxLog::FlushActive();

	if (status.state == SLEEPY_DONE)
		return session;

	std::wstring text = wstr(status.text);
	sleepy_session_free(session);
	if (status.state == SLEEPY_CANCELLED)
		return nullptr;

	if (!sampled)
		throw SleepyException(text);
	wxLogError("%ls\n", text);
	wxLog::FlushActive();
	return nullptr;
}

static std::unique_ptr<wxProgressDialog> databaseProgressDialog;

// Shows the loading and scanning stages of an open or reload in a progress dialog.
bool ShowLoadProgress(void *, SleepyStr message, int done, int total)
{
	if (done < 0)
	{
		databaseProgressDialog.reset();
		return true;
	}
	if (!databaseProgressDialog)
		databaseProgressDialog.reset(new wxProgressDialog(APPNAME, message.chars,
			total > 0 ? total : 1, theMainWin, wxPD_APP_MODAL|wxPD_AUTO_HIDE));
	if (total == 0)
		return databaseProgressDialog->Pulse(message.chars);
	return databaseProgressDialog->Update(done, message.chars);
}

/// Opens the capture in a new main window, which takes it over.
void ProfilerGUI::ShowCapture(SleepyCapture *capture)
{
	std::unique_ptr<SleepyCapture, decltype(&sleepy_capture_close)> owner(capture, sleepy_capture_close);

	SleepyStats stats;
	if (sleepy_capture_statistics(capture, &stats) != SLEEPY_OK)
		throw SleepyException(wstr(sleepy_last_error()));
	std::wstring path = wstr(stats.path);

	MainWin *frame = new MainWin(wxString::Format("%s - %s", APPNAME, path), capture);
	owner.release(); // MainWin owns the capture after construction.
	frame->Show(TRUE);
	frame->Update();
	frame->Raise();
	frame->reset();
}

/// Returns the finished session of a capture, or null with open_filename set when the
/// user chose a file, or empty when the user quit or aborted the capture.
SleepySession *ProfilerGUI::ObtainProfileData(std::wstring& open_filename)
{
	while (true)
	{
		std::unique_ptr<ThreadPicker> threadpicker(new ThreadPicker);
		int mode = threadpicker->ShowModal();
		wxLog::FlushActive();

		SleepyLaunchOptions launch = {};
		SleepyAttachOptions attach = {};
		AttachInfo info;
		std::wstring run_filename, run_cwd;

		switch (mode)
		{
		case ThreadPicker::QUIT:
			return nullptr;

		case ThreadPicker::OPEN:
			open_filename = threadpicker->open_filename;
			return nullptr;

		case ThreadPicker::ATTACH:
			// The picker's timers sample the target through dbghelp, which must not
			// run beside the capture, so it goes before the capture starts.
			info = std::move(threadpicker->attach_info);
			attach.pid = info.pid;
			attach.follow_new_threads = info.follow;
			attach.time_limit_s = info.limit;
			attach.thread_count = (int)info.threads.size();
			attach.threads = info.threads.data();
			break;

		case ThreadPicker::RUN:
			run_filename = threadpicker->run_filename;
			run_cwd = threadpicker->run_cwd;
			launch.command_line = sleepyStr(run_filename);
			launch.working_dir = sleepyStr(run_cwd);
			launch.delay_s = (int)cmdline_delay;
			// The picker's "Profile for set time" applies to a launch as it does to an attach.
			launch.time_limit_s = threadpicker->time_check->IsChecked() &&
										  threadpicker->time_ctrl->GetValidator()->TransferFromWindow()
									  ? threadpicker->time_value
									  : -1;
			break;
		}
		threadpicker.reset();

		try
		{
			return mode == ThreadPicker::RUN ? Profile(&launch, nullptr) : Profile(nullptr, &attach);
		}
		catch (SleepyException &e)
		{
			wxLogError("%ls\n", e.wwhat());
			wxMessageBox(L"Error: " + e.wwhat(), L"Profiler Error", wxOK | wxCENTRE);
		}
	}
}

bool ProfilerGUI::OnInit()
{
#ifndef _DEBUG
	if (getenv("SLEEPY_SILENT_CRASH"))
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#ifdef _MSC_VER
	else
		cbStartup();
#endif
#endif

	wxInitAllImageHandlers();
	try
	{
		sleepy_icon = wxICON(sleepy);

		// Make a default cache in their user directory.
		wxString symCache = wxStandardPaths::Get().GetUserLocalDataDir();

		guiPrefs.symSearchPath.SetConfigValue(config.Read("SymbolSearchPath", "").ToStdWstring());
		guiPrefs.useSymServer.SetConfigValue(config.Read("UseSymbolServer", 1) != 0);
		guiPrefs.symServer.SetConfigValue(config.Read("SymbolServer", "https://msdl.microsoft.com/download/symbols").ToStdWstring());
		guiPrefs.symCacheDir.SetConfigValue(config.Read("SymbolCache", symCache).ToStdWstring());
		guiPrefs.useWinePref = config.Read("UseWine", (long)0) != 0;
		guiPrefs.appearance = (Theme)config.ReadLong("Appearance", System);
		guiPrefs.saveMinidump.SetConfigValue(config.Read("SaveMinidump", -1));
		guiPrefs.throttle.SetConfigValue(GuiPrefs::ValidateThrottle(config.Read("SpeedThrottle", 100)));

#if wxCHECK_VERSION(3, 3, 0)
		switch (guiPrefs.appearance)
		{
		case Light:
			SetAppearance(Appearance::Light);
			break;
		case Dark:
			SetAppearance(Appearance::Dark);
			break;
		case System:
			SetAppearance(Appearance::System);
			break;
		}
#endif

		m_fileHistory.Load(config);

		captureWin = new CaptureWin();

		if (!wxApp::OnInit())
			return false;

		InitializeGuiPersistence();

		return true;
	}
	catch (SleepyException &e)
	{
		wxLogError("%ls\n", e.wwhat());
	}
	catch (std::exception &e)
	{
		wxLogError("%s\n", e.what());
	}
	return false;
}

bool ProfilerGUI::OnExceptionInMainLoop()
{
	throw;
}

bool ProfilerGUI::ProcessIdle()
{
	bool result = wxApp::ProcessIdle();
	HandleInit();
	return result;
}

void ProfilerGUI::HandleInit()
{
	if (initialized)
		return;

	initialized = true;

	SetExitOnFrameDelete(false);

	int status = 0;
	try
	{
		if (Run())
		{
			SetExitOnFrameDelete(true);
			return;
		}
	}
	catch (SleepyException &e)
	{
		wxLogError("%ls\n", e.wwhat());
		status = 1;
	}
	wxEventLoop::GetActive()->Exit(status);
}

namespace {

// wxLogStderr also copies every message to wxMessageOutputDebug in GUI apps,
// which on Windows writes it to stderr a second time.
class CmdlineLog : public wxLogStderr
{
protected:
	void DoLogText(const wxString& msg) override
	{
		wxMessageOutputStderr::Output(msg);
	}
};

}

/// Returns true if a frame is still active.
bool ProfilerGUI::Run()
{
	if (!ApplyPrefs())
		return false;

	// Explicitly create and set the default logger, so other threads use it.
	// Otherwise, wxWidgets will create a default logger on request,
	// but only by the request of the main thread.
	// Log messages for other threads will be discarded.
	// note : logger was already created inside ProcessIdle that was called before Run, need to delete it
	const bool from_cmdline = !cmdline_run.empty() || !cmdline_attach.empty();
	if (from_cmdline)
		delete wxLog::SetActiveTarget(new CmdlineLog);
	else
		delete wxLog::SetActiveTarget(new wxLogGui);

	std::wstring filename;
	SleepySession *session = nullptr;
	std::unique_ptr<SleepySession, decltype(&sleepy_session_free)> owner(nullptr, sleepy_session_free);

	if (!cmdline_run.empty())
	{
		SleepyLaunchOptions launch = {};
		launch.command_line = sleepyStr(cmdline_run);
		launch.delay_s = (int)cmdline_delay;
		launch.time_limit_s = (int)cmdline_timeout;
		session = Profile(&launch, nullptr);
		if (!session)
			return false;
	}
	else if (!cmdline_attach.empty())
	{
		unsigned pid;
		try
		{
			pid = std::stoul(cmdline_attach);
		}
		catch (const std::exception&)
		{
			throw SleepyException(L"Not valid process id: " + cmdline_attach);
		}
		SleepyAttachOptions attach = {};
		attach.pid = pid;
		attach.delay_s = (int)cmdline_delay;
		attach.time_limit_s = (int)cmdline_timeout;
		attach.thread_count = (int)cmdline_thread_ids.size();
		attach.threads = cmdline_thread_ids.data();
		session = Profile(nullptr, &attach);
		if (!session)
			return false;
	}
	else if (!cmdline_load.empty())
		filename = cmdline_load;
	else
	{
		session = ObtainProfileData(filename);
		if (!session && filename.empty())
			return false; // Profiling was aborted
	}
	owner.reset(session);

	if (!cmdline_save.empty())
	{
		if (session)
		{
			if (sleepy_session_save_result(session, sleepyStr(cmdline_save)) != SLEEPY_OK)
				throw SleepyException(wstr(sleepy_last_error()));
		}
		else
			wenforce(CopyFile(filename.c_str(), cmdline_save.c_str(), FALSE), "Saving profile data");
		return false;	// No GUI, just save and exit
	}

	SleepyCapture *capture;
	const bool collapse_os = config.Read("MainWinCollapseOS", 1) != 0;
	SleepyErr err = session ? sleepy_session_open_result(session, collapse_os, ShowLoadProgress, nullptr, &capture)
							: sleepy_capture_open(sleepyStr(filename), collapse_os, ShowLoadProgress, nullptr, &capture);
	if (err != SLEEPY_OK)
		throw SleepyException(wstr(sleepy_last_error()));
	owner.reset(); // the capture owns the result file now

	ShowCapture(capture);
	return true;
}

int ProfilerGUI::OnExit()
{
	config.Write("SymbolSearchPath", wxString(guiPrefs.symSearchPath.GetConfigValue()));
	config.Write("UseSymbolServer", guiPrefs.useSymServer.GetConfigValue());
	config.Write("SymbolServer", wxString(guiPrefs.symServer.GetConfigValue()));
	config.Write("SymbolCache", wxString(guiPrefs.symCacheDir.GetConfigValue()));
	config.Write("UseWine", guiPrefs.useWinePref);
	config.Write("Appearance", (long)guiPrefs.appearance);
	config.Write("SaveMinidump", guiPrefs.saveMinidump.GetConfigValue());
	config.Write("SpeedThrottle", guiPrefs.throttle.GetConfigValue());

	m_fileHistory.Save(config);

	return wxApp::OnExit();
}

void ProfilerGUI::OnInitCmdLine(wxCmdLineParser& parser)
{
	//parser.DisableLongOptions();
	parser.SetDesc(g_cmdLineDesc);
	parser.SetSwitchChars("/-");
#ifdef SLEEPY_CONSOLE
	// Command line errors go to stderr, not a dialog.
	delete wxLog::SetActiveTarget(new CmdlineLog);
#endif
}

bool ProfilerGUI::OnCmdLineParsed(wxCmdLineParser& parser)
{
	wxString param;
	long long_param;

	// command line options that override saved setting, will not replace
	//   the data in the saved config.

	if (parser.Found("q"))
		wxLog::EnableLogging(false);

	if (parser.Found("r") && parser.Found("i"))
	{
		parser.Usage();
		return false;
	}
	if (parser.Found("r") && parser.Found("a"))
	{
		wxLogError("/r and /a cannot be used together.");
		return false;
	}
	if (parser.Found("thread") && !parser.Found("a"))
	{
		wxLogError("/thread needs /a to say which process the threads belong to.");
		return false;
	}

	if (parser.Found("i", &param))
		cmdline_load = param;
	if (parser.GetParamCount())
		cmdline_load = parser.GetParam(0);
	if (parser.Found("o", &param))
		cmdline_save = param;
	if (parser.Found("d", &cmdline_delay))
	{
		if (cmdline_delay < 0 || cmdline_delay > std::numeric_limits<int>::max() / 1000)
		{
			wxLogError("Delay must be between 0 and %d seconds.",
				std::numeric_limits<int>::max() / 1000);
			return false;
		}
	}
	else
		cmdline_delay = 0;
	if (parser.Found("t", &cmdline_timeout))
	{
		if (cmdline_timeout < 1)
		{
			wxLogError("Capture time must be at least 1 second.");
			return false;
		}
	}
	else
		cmdline_timeout = -1;
	if (parser.Found("r", &param))
		cmdline_run = param;
	if (parser.Found("a", &param))
		cmdline_attach = param;
	if (parser.Found("thread", &param))
	{
		auto tids_str = wxSplit(param,',');
		for (const auto& tid_str : tids_str)
		{
			long tid;
			if (!tid_str.ToLong(&tid) || tid <= 0)
			{
				// Profiling a different set of threads than asked for would mislead.
				wxLogError("Malformed thread ID in /thread option: \"%s\"", tid_str);
				return false;
			}
			if (std::find(cmdline_thread_ids.begin(), cmdline_thread_ids.end(), (unsigned)tid) == cmdline_thread_ids.end())
				cmdline_thread_ids.push_back(tid);
		}
	}
	if (parser.Found("minidump",&long_param))
		guiPrefs.saveMinidump.Override(long_param);
	if (parser.Found("samplerate",&long_param))
		guiPrefs.throttle.Override(GuiPrefs::ValidateThrottle(long_param));
	if (parser.Found("cpuonly"))
		guiPrefs.cpuOnly = true;
	if (parser.Found("wine"))
		guiPrefs.useWineSwitch = true;
	if (parser.Found("mingw"))
		guiPrefs.useMingwSwitch = true;
	if (parser.Found("mt"))
		guiPrefs.attachMode = SLEEPY_ATTACH_MAIN_THREAD;
	if (parser.Found("mbt"))
		guiPrefs.attachMode = SLEEPY_ATTACH_BUSIEST_THREAD;
	if (parser.Found("symsearchpath", &param))
		guiPrefs.symSearchPath.Override(param.ToStdWstring());
	if (parser.Found("symcachedir", &param))
		guiPrefs.symCacheDir.Override(param.ToStdWstring());
	if (auto state = parser.FoundSwitch("usesymserver"))
		guiPrefs.useSymServer.Override(state == wxCMD_SWITCH_ON);
	if (parser.Found("symserver", &param))
		guiPrefs.symServer.Override(param.ToStdWstring());

	return true;
}

wxFileHistory *ProfilerGUI::getFileHistory()
{
	return &m_fileHistory;
}
