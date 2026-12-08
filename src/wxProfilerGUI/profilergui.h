/*=====================================================================
profilergui.h
-------------
File created by ClassTemplate on Sun Mar 13 18:16:34 2005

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

#include <algorithm>
#include <memory>
#include <wx/config.h>
#include <wx/app.h>
#include <wx/filehistory.h>
#include "../core/sleepyapi.h"
#include "../profiler/prefs.h"
#include <string>
#include <vector>

extern wxIcon sleepy_icon;

class ThreadPicker;

enum Theme
{
	Light,
	Dark,
	System
};

// The settings as the GUI keeps them: what is saved, and what the command line overrides.
struct GuiPrefs
{
	OverridableOption<std::wstring> symSearchPath;
	OverridableOption<bool> useSymServer = false;
	OverridableOption<std::wstring> symCacheDir;
	OverridableOption<std::wstring> symServer;
	OverridableOption<int> saveMinidump = -1; // Save minidump after X seconds. -1 = disabled
	OverridableOption<int> throttle = 100;

	bool useWinePref = false, useWineSwitch = false, useMingwSwitch = false;
	bool cpuOnly = false; // Weight samples by the CPU time the thread used, leaving out waits.
	Theme appearance = System;
	SleepyAttachMode attachMode = SLEEPY_ATTACH_ALL_THREADS;

	static int ValidateThrottle(int value) { return std::clamp(value, 1, 100); }
};

extern GuiPrefs guiPrefs;

// Passes the settings to the core (the first call initializes it). Call after changing
// guiPrefs. Logs and returns false on failure.
bool ApplyPrefs();

inline SleepyStr sleepyStr(const std::wstring& s)
{
	return SleepyStr{(int)s.size(), s.c_str()};
}

inline std::wstring wstr(SleepyStr s)
{
	return std::wstring(s.chars, s.len);
}

// The progress callback for opens and reloads: a modal progress dialog.
bool ShowLoadProgress(void *ctx, SleepyStr message, int done, int total);

/*=====================================================================
ProfilerGUI
-----------
the main app
=====================================================================*/
class ProfilerGUI : public wxApp
{
public:
	ProfilerGUI();
	bool OnInit() override;
	bool OnExceptionInMainLoop() override;
	bool ProcessIdle() override;
	int OnExit() override;

	static void ShowAboutBox();
	static wxString PromptOpen(wxWindow *parent);

	wxAppTraits *CreateTraits() override;

	wxFileHistory *getFileHistory();

protected:
	void OnInitCmdLine(wxCmdLineParser& parser) override;
	bool OnCmdLineParsed(wxCmdLineParser& parser) override;

private:
	void HandleInit();
	bool Run();

	SleepySession *Profile(const SleepyLaunchOptions *launch, const SleepyAttachOptions *attach);
	void ShowCapture(SleepyCapture *capture);
	SleepySession *ObtainProfileData(std::wstring& open_filename);

	class CaptureWin *captureWin;
	bool initialized;
	wxFileHistory m_fileHistory;
};

wxDECLARE_APP(ProfilerGUI);

extern wxConfig config;
