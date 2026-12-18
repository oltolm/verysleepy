// Runs sleepy.com against a target and checks the capture it writes.
//
// capturetest --sleepy PATH --out FILE [--mode run|attach|none] [--target PATH] [--target-args ARGS]
//             [--arg SLEEPY_ARG]... [--exit CODE|any] [--timeout SECONDS]
//             [--share THREAD=MIN..MAX]... [--ratio THREAD/THREAD=MIN..MAX]...
//             [--frame THREAD=FUNCTION]... [--chain THREAD=INNER/OUTER]...
//             [--module FUNCTION=MODULE]... [--only THREAD,...] [--folded FUNCTION]...
//
// --share: the thread's sampled time as a share of the capture duration.
// --ratio: one thread's sampled time divided by another's; unlike --share it doesn't
//          depend on how much CPU the machine had to spare.
// --frame: at least 90% of the thread's time is in stacks that contain FUNCTION.
// --chain: at least 90% of the thread's stacks with INNER also contain OUTER, its caller:
//          the walk gets out of INNER.
// --module: FUNCTION appears in the capture, always under MODULE.
// --only:  the named threads are exactly the ones with samples.
// --folded: the --out file holds folded stacks for flamegraph.pl instead of a capture:
//           every line is "frame;...;frame count" in ms, and FUNCTION appears in a stack.
// --convert: sleepy opens /i:FILE instead of capturing /r or /a; with --mode none this
//            tests the /i + /o + /flamegraph conversion of a saved profile.
//            With --mode same-file, --out is a copy of FILE and /i a hard link to that copy,
//            which must come through unchanged.
// --timeout: how long sleepy may run before it and its target are killed (default 60).
#include <miniz.h>
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

struct Share { std::string thread; double min, max; };
struct Ratio { std::string thread, of; double min, max; };
struct Frame { std::string thread, function; };
struct Chain { std::string thread, inner, outer; };

static std::string narrow(const std::wstring &s)
{
	return std::string(s.begin(), s.end());
}

static std::vector<std::string> lines(const std::string &text)
{
	std::vector<std::string> out;
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line))
	{
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		out.push_back(line);
	}
	return out;
}

// Reads one "quoted" field as the sampler writes it, starting at pos.
static std::string readQuoted(const std::string &line, size_t &pos)
{
	std::string out;
	pos = line.find('"', pos);
	if (pos == std::string::npos)
		return out;
	for (++pos; pos < line.size() && line[pos] != '"'; ++pos)
	{
		if (line[pos] == '\\' && pos + 1 < line.size())
			++pos;
		out += line[pos];
	}
	++pos;
	return out;
}

static std::string readFile(const std::wstring &path)
{
	std::string text;
	FILE *file = _wfopen(path.c_str(), L"rb");
	if (!file)
		return text;
	char buf[4096];
	size_t got;
	while ((got = std::fread(buf, 1, sizeof buf, file)) > 0)
		text.append(buf, got);
	fclose(file);
	return text;
}

static int fail(const char *message)
{
	std::fprintf(stderr, "FAIL: %s\n", message);
	return 1;
}

int main()
{
	int argc;
	wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

	std::wstring sleepy, target, targetArgs, out, mode = L"run", convert;
	std::vector<std::wstring> sleepyArgs;
	int expectedExit = 0;
	bool anyExit = false; // --exit any: only check that sleepy finishes
	int timeoutSeconds = 60;
	std::vector<Share> shares;
	std::vector<Ratio> ratios;
	std::vector<Frame> frames;
	std::vector<Chain> chains;
	std::map<std::string, std::string> moduleOf;
	std::set<std::string> only;
	std::vector<std::string> foldedNames;
	bool checkOnly = false;

	for (int i = 1; i + 1 < argc; i += 2)
	{
		std::wstring opt = argv[i], val = argv[i + 1];
		std::string v = narrow(val);
		if (opt == L"--sleepy") sleepy = val;
		else if (opt == L"--target") target = val;
		else if (opt == L"--convert") convert = val;
		else if (opt == L"--target-args") targetArgs = L" " + val;
		else if (opt == L"--out") out = val;
		else if (opt == L"--mode") mode = val;
		else if (opt == L"--arg") sleepyArgs.push_back(val);
		else if (opt == L"--exit")
		{
			anyExit = v == "any";
			expectedExit = std::atoi(v.c_str());
		}
		else if (opt == L"--timeout") timeoutSeconds = std::atoi(v.c_str());
		else if (opt == L"--share")
		{
			size_t eq = v.find('='), dots = v.find("..");
			if (eq == std::string::npos || dots == std::string::npos)
				return fail("--share needs THREAD=MIN..MAX");
			shares.push_back({v.substr(0, eq), std::atof(v.substr(eq + 1, dots - eq - 1).c_str()),
							  std::atof(v.substr(dots + 2).c_str())});
		}
		else if (opt == L"--ratio")
		{
			size_t slash = v.find('/'), eq = v.find('='), dots = v.find("..");
			if (slash == std::string::npos || eq == std::string::npos || dots == std::string::npos)
				return fail("--ratio needs THREAD/THREAD=MIN..MAX");
			ratios.push_back({v.substr(0, slash), v.substr(slash + 1, eq - slash - 1),
							  std::atof(v.substr(eq + 1, dots - eq - 1).c_str()),
							  std::atof(v.substr(dots + 2).c_str())});
		}
		else if (opt == L"--module")
		{
			size_t eq = v.find('=');
			if (eq == std::string::npos)
				return fail("--module needs FUNCTION=MODULE");
			moduleOf[v.substr(0, eq)] = v.substr(eq + 1);
		}
		else if (opt == L"--chain")
		{
			size_t eq = v.find('='), slash = v.find('/');
			if (eq == std::string::npos || slash == std::string::npos || slash < eq)
				return fail("--chain needs THREAD=INNER/OUTER");
			chains.push_back({v.substr(0, eq), v.substr(eq + 1, slash - eq - 1), v.substr(slash + 1)});
		}
		else if (opt == L"--frame")
		{
			size_t eq = v.find('=');
			if (eq == std::string::npos)
				return fail("--frame needs THREAD=FUNCTION");
			frames.push_back({v.substr(0, eq), v.substr(eq + 1)});
		}
		else if (opt == L"--only")
		{
			checkOnly = true;
			std::istringstream names(v);
			std::string name;
			while (std::getline(names, name, ','))
				only.insert(name);
		}
		else if (opt == L"--folded")
			foldedNames.push_back(v);
		else
		{
			std::fprintf(stderr, "unknown option %ls\n", opt.c_str());
			return 2;
		}
	}
	if (sleepy.empty() || out.empty())
		return fail("--sleepy and --out are required");

	DeleteFileW(out.c_str());

	PROCESS_INFORMATION targetProcess = {};
	std::wstring cmd = L"\"" + sleepy + L"\"";
	const std::wstring link = out + L".link";
	if (mode == L"same-file")
	{
		DeleteFileW(link.c_str());
		if (!CopyFileW(convert.c_str(), out.c_str(), TRUE) || !CreateHardLinkW(link.c_str(), out.c_str(), NULL))
			return fail("could not set up the input");
		cmd += L" \"/i:" + link + L"\"";
	}
	else if (!convert.empty())
		cmd += L" \"/i:" + convert + L"\"";
	else if (mode == L"run")
		cmd += L" \"/r:" + target + targetArgs + L"\"";
	else if (mode == L"attach")
	{
		STARTUPINFOW si = {};
		si.cb = sizeof(si);
		std::wstring targetCmd = L"\"" + target + L"\"" + targetArgs;
		if (!CreateProcessW(NULL, &targetCmd[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL,
							&si, &targetProcess))
			return fail("could not start the target");
		Sleep(1000); // let its threads start and name themselves
		cmd += L" /a:" + std::to_wstring(targetProcess.dwProcessId);
	}
	cmd += L" \"/o:" + out + L"\"";
	for (const std::wstring &arg : sleepyArgs)
		cmd += L" " + arg;

	std::printf("%ls\n", cmd.c_str());
	std::fflush(stdout);

	// A job, so that a timeout also kills the target sleepy launched with /r.
	HANDLE job = CreateJobObjectW(NULL, NULL);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi = {};
	if (!CreateProcessW(NULL, &cmd[0], NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi))
		return fail("could not start sleepy");
	AssignProcessToJobObject(job, pi.hProcess);
	ResumeThread(pi.hThread);
	DWORD waited = WaitForSingleObject(pi.hProcess, timeoutSeconds * 1000);
	if (waited != WAIT_OBJECT_0)
		TerminateJobObject(job, 1);
	DWORD exitCode = 1;
	GetExitCodeProcess(pi.hProcess, &exitCode);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	CloseHandle(job);
	if (targetProcess.hProcess)
	{
		TerminateProcess(targetProcess.hProcess, 0);
		CloseHandle(targetProcess.hThread);
		CloseHandle(targetProcess.hProcess);
	}

	if (waited != WAIT_OBJECT_0)
	{
		std::fprintf(stderr, "FAIL: sleepy did not finish within %d s\n", timeoutSeconds);
		return 1;
	}
	std::printf("exit code %lu\n", exitCode);
	if (anyExit)
		return 0;
	if ((int)exitCode != expectedExit)
		return fail("unexpected exit code");
	if (mode == L"same-file")
	{
		std::string before = readFile(convert);
		if (before.empty() || readFile(out) != before)
			return fail("the input was changed");
	}
	if (expectedExit != 0)
		return 0;

	if (!foldedNames.empty())
	{
		// The --out file is folded stacks for flamegraph.pl: "frame;...;frame count", in ms.
		std::string text = readFile(out);
		if (text.empty())
			return fail("no folded stacks written");
		std::set<std::string> seen;
		long long total = 0;
		int failures = 0;
		for (const std::string &line : lines(text))
		{
			size_t sp = line.rfind(' ');
			if (sp == std::string::npos)
			{
				std::fprintf(stderr, "FAIL: folded line without a count: %s\n", line.c_str());
				++failures;
				continue;
			}
			char *end = nullptr;
			long long count = std::strtoll(line.c_str() + sp + 1, &end, 10);
			if (*end != '\0' || count <= 0)
			{
				std::fprintf(stderr, "FAIL: folded line is not \"stack count\": %s\n", line.c_str());
				++failures;
				continue;
			}
			total += count;
			std::string stack = line.substr(0, sp);
			for (size_t start = 0;;)
			{
				size_t semi = stack.find(';', start);
				seen.insert(stack.substr(start, semi == std::string::npos ? std::string::npos : semi - start));
				if (semi == std::string::npos)
					break;
				start = semi + 1;
			}
		}
		if (total <= 0)
		{
			std::fprintf(stderr, "FAIL: the folded stacks hold no samples\n");
			++failures;
		}
		for (const std::string &name : foldedNames)
			if (!seen.count(name))
			{
				std::fprintf(stderr, "FAIL: no folded stack contains %s\n", name.c_str());
				++failures;
			}
		if (failures)
			return 1;
		std::printf("folded stacks: %lld ms in %zu distinct frames\n", total, seen.size());
		return 0;
	}

	// Read the capture.
	std::map<std::string, std::string> entries;
	{
		FILE *file = _wfopen(out.c_str(), L"rb");
		if (!file)
			return fail("no capture written");
		mz_zip_archive zip = {};
		if (!mz_zip_reader_init_cfile(&zip, file, 0, 0))
			return fail("capture is not a zip file");
		for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i)
		{
			mz_zip_archive_file_stat stat;
			size_t size;
			void *data;
			if (!mz_zip_reader_file_stat(&zip, i, &stat) ||
				!(data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0)))
				return fail("could not read a capture entry");
			entries[stat.m_filename] = std::string((const char *)data, size);
			mz_free(data);
		}
		mz_zip_reader_end(&zip);
		fclose(file);
	}
	for (const char *name : {"Stats.txt", "Symbols.txt", "Callstacks.txt", "Threads.txt"})
		if (!entries.count(name))
			return fail("capture is missing an entry");

	double duration = 0;
	for (const std::string &line : lines(entries["Stats.txt"]))
		if (line.compare(0, 10, "Duration: ") == 0)
			duration = std::atof(line.c_str() + 10);
	if (duration <= 0 && !(shares.empty() && ratios.empty()))
		return fail("capture has no duration");

	std::map<unsigned long long, std::string> procs;
	std::map<std::string, std::set<std::string>> modulesSeen;
	for (const std::string &line : lines(entries["Symbols.txt"]))
	{
		size_t pos = 0;
		unsigned long long addr = std::strtoull(line.c_str(), NULL, 16);
		std::string module = readQuoted(line, pos);
		std::string proc = readQuoted(line, pos);
		procs[addr] = proc;
		if (moduleOf.count(proc))
			modulesSeen[proc].insert(module);
	}

	std::map<std::string, std::string> threadNames;
	{
		std::vector<std::string> t = lines(entries["Threads.txt"]);
		for (size_t i = 0; i + 1 < t.size(); i += 2)
			threadNames[t[i]] = t[i + 1];
	}

	// Per thread name: total time, and time per function on the stack.
	std::map<std::string, double> totals;
	std::map<std::string, std::map<std::string, double>> byFunction;
	std::vector<double> chainInner(chains.size()), chainBoth(chains.size());
	std::set<std::string> stack;
	for (const std::string &line : lines(entries["Callstacks.txt"]))
	{
		std::istringstream in(line);
		if (line.find("0x") != std::string::npos)
		{
			stack.clear();
			std::string addr;
			while (in >> addr)
				stack.insert(procs[std::strtoull(addr.c_str(), NULL, 16)]);
			continue;
		}
		std::string tid;
		double count;
		while (in >> tid >> count)
		{
			std::string name = threadNames.count(tid) ? threadNames[tid] : tid;
			totals[name] += count;
			for (const std::string &function : stack)
				byFunction[name][function] += count;
			for (size_t c = 0; c < chains.size(); ++c)
				if (chains[c].thread == name && stack.count(chains[c].inner))
				{
					chainInner[c] += count;
					if (stack.count(chains[c].outer))
						chainBoth[c] += count;
				}
		}
	}

	std::printf("duration %.3f s\n", duration);
	for (const auto &t : totals)
		std::printf("  %-10s %7.3f s  %5.1f%%\n", t.first.c_str(), t.second, 100 * t.second / duration);

	int failures = 0;
	for (const Share &s : shares)
	{
		double share = totals[s.thread] / duration;
		if (share < s.min || share > s.max)
		{
			std::fprintf(stderr, "FAIL: thread %s has %.3f of the capture, expected %.2f..%.2f\n",
						 s.thread.c_str(), share, s.min, s.max);
			++failures;
		}
	}
	for (const Ratio &r : ratios)
	{
		double of = totals[r.of];
		double ratio = of > 0 ? totals[r.thread] / of : 0;
		if (of <= 0 || ratio < r.min || ratio > r.max)
		{
			std::fprintf(stderr, "FAIL: %s/%s is %.3f, expected %.2f..%.2f\n", r.thread.c_str(),
						 r.of.c_str(), ratio, r.min, r.max);
			++failures;
		}
	}
	for (const auto &m : moduleOf)
	{
		const std::set<std::string> &seen = modulesSeen[m.first];
		if (seen != std::set<std::string>{m.second})
		{
			std::string got;
			for (const std::string &s : seen)
				got += " \"" + s + "\"";
			std::fprintf(stderr, "FAIL: %s is in module(s)%s, expected \"%s\"\n", m.first.c_str(),
						 seen.empty() ? " (none: not in the capture)" : got.c_str(), m.second.c_str());
			++failures;
		}
	}
	for (const Frame &f : frames)
	{
		double total = totals[f.thread];
		double in = byFunction[f.thread][f.function];
		if (total <= 0 || in < 0.9 * total)
		{
			std::fprintf(stderr, "FAIL: thread %s has %.3f of %.3f s in stacks with %s, expected 90%%\n",
						 f.thread.c_str(), in, total, f.function.c_str());
			++failures;
		}
	}
	for (size_t c = 0; c < chains.size(); ++c)
	{
		const Chain &ch = chains[c];
		if (chainInner[c] <= 0 || chainBoth[c] < 0.9 * chainInner[c])
		{
			std::fprintf(stderr, "FAIL: thread %s has %.3f of %.3f s in stacks with %s also under %s, expected 90%%\n",
						 ch.thread.c_str(), chainBoth[c], chainInner[c], ch.inner.c_str(), ch.outer.c_str());
			++failures;
		}
	}
	if (checkOnly)
	{
		std::set<std::string> sampled;
		for (const auto &t : totals)
			if (t.second > 0)
				sampled.insert(t.first);
		if (sampled != only)
		{
			std::fprintf(stderr, "FAIL: sampled threads differ from --only\n");
			++failures;
		}
	}
	return failures ? 1 : 0;
}
