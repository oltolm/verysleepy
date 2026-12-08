// region-tidy: clang-tidy with the region checks, and only those.
//
// The checks are a clang-tidy module. clang-tidy loads modules as plugins,
// but the one MSYS2 ships links its checks in, which a plugin on Windows
// cannot register beside; so the module is linked into a driver of its own.
//
// Run through the build, which says where clang's own headers are - a driver
// outside clang's tree cannot find them, and on Windows LLVM reads the
// command line again from the system, so it cannot be told here:
//
//     cmake --build --preset asan --target regions
//
// The build passes each check `ProjectRoot`, the absolute checkout directory;
// declarations outside it and beneath its `third_party` are not the project's to
// annotate. A direct invocation must pass each check that option too.
//
// `regions` must stay clean, and `regions-unmarked` too: a new field
// says where it points, and every store into one must have known provenance.
// A mark on a parameter, local or function return expresses a boundary the
// checker cannot infer. `regions-stale` keeps a pointer into a container's
// storage from being read after the container may have moved it.

#include "RegionCheck.h"
#include "StaleCheck.h"

#include "clang-tidy/ClangTidyModule.h"
#include "clang-tidy/tool/ClangTidyMain.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Program.h"

#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace region_tidy {

class Module : public clang::tidy::ClangTidyModule {
      public:
        void addCheckFactories(
                clang::tidy::ClangTidyCheckFactories &factories) override
        {
                factories.registerCheck<RegionCheck>("regions");
                factories.registerCheck<UnmarkedCheck>("regions-unmarked");
                factories.registerCheck<StaleCheck>("regions-stale");
        }
};

} // namespace region_tidy

static clang::tidy::ClangTidyModuleRegistry::Add<region_tidy::Module>
        registered("regions-module", "Regions: where a pointer may point.");

// `-j N`: each source file run by a run of this program, N at a time, their
// output printed when all have ended, each diagnostic once. Options give their
// value after '=', all but -p; what follows `--` goes to every run.
//
// `--reports=dir`: each file's output and exit code kept in dir, and what is
// printed and returned all that dir holds: a file run before and not now
// keeps its report.
static int parallel(int argc, const char **argv, unsigned jobs)
{
        std::vector<llvm::StringRef> options;
        std::vector<llvm::StringRef> files;
        std::vector<llvm::StringRef> tail;
        std::string reports;

        for (int i = 1; i < argc; i++) {
                llvm::StringRef a(argv[i]);

                if (a == "--") {
                        tail.assign(argv + i, argv + argc);
                        break;
                }

                if (a == "-j") {
                        i++;
                } else if (a.starts_with("-j")) {
                        continue;
                } else if (a.consume_front("--reports=")) {
                        reports = a.str();
                } else if (a == "-p" && i + 1 < argc) {
                        options.push_back(a);
                        options.push_back(argv[++i]);
                } else if (a.starts_with("-")) {
                        options.push_back(a);
                } else {
                        files.push_back(a);
                }
        }

        std::string self = llvm::sys::fs::getMainExecutable(
                argv[0], reinterpret_cast<void *>(&parallel));

        struct Run {
                llvm::sys::ProcessInfo process;
                std::string out;
                std::string err;
                std::string code;
                bool running = false;
        };
        std::vector<Run> runs(files.size());
        int result = 0;
        size_t next = 0;
        size_t running = 0;

        if (!reports.empty() && llvm::sys::fs::create_directories(reports)) {
                llvm::errs() << "region-tidy: cannot make " << reports << "\n";
                return 1;
        }

        while (next < files.size() || running > 0) {
                if (next < files.size() && running < jobs) {
                        Run &run = runs[next];
                        std::vector<llvm::StringRef> args{self};

                        args.insert(args.end(), options.begin(), options.end());
                        args.push_back(files[next]);
                        args.insert(args.end(), tail.begin(), tail.end());
                        next++;

                        if (reports.empty()) {
                                llvm::SmallString<128> out;
                                llvm::SmallString<128> err;

                                if (llvm::sys::fs::createTemporaryFile("region-tidy", "out",
                                                                       out) ||
                                    llvm::sys::fs::createTemporaryFile("region-tidy", "err",
                                                                       err)) {
                                        llvm::errs() << "region-tidy: cannot make a "
                                                        "temporary file\n";
                                        result = 1;
                                        continue;
                                }

                                run.out = out.str().str();
                                run.err = err.str().str();
                        } else {
                                std::string base =
                                        reports + "/" +
                                        std::to_string(std::hash<std::string>{}(
                                                args[options.size() + 1].str()));

                                run.out = base + ".out";
                                run.err = base + ".err";
                                run.code = base + ".code";
                        }

                        std::optional<llvm::StringRef> redirects[] = {
                                std::nullopt, llvm::StringRef(run.out),
                                llvm::StringRef(run.err)};
                        std::string message;
                        run.process = llvm::sys::ExecuteNoWait(self, args, std::nullopt,
                                                               redirects, 0, &message);

                        if (run.process.Pid == llvm::sys::ProcessInfo::InvalidPid) {
                                llvm::errs() << "region-tidy: cannot run " << self << ": "
                                             << message << "\n";
                                result = 1;
                                continue;
                        }

                        run.running = true;
                        running++;
                        continue;
                }

                bool ended = false;

                for (Run &run : runs) {
                        if (!run.running) {
                                continue;
                        }

                        llvm::sys::ProcessInfo done =
                                llvm::sys::Wait(run.process, 0, nullptr, nullptr, true);

                        if (done.Pid == 0) {
                                continue;
                        }

                        run.running = false;
                        running--;
                        ended = true;

                        int code = done.ReturnCode > 0 ? done.ReturnCode
                                   : done.ReturnCode < 0 ? 1
                                                         : 0;

                        if (!run.code.empty()) {
                                std::error_code ec;
                                llvm::raw_fd_ostream file(run.code, ec);

                                file << code;
                        } else if (code != 0 && result == 0) {
                                result = code;
                        }
                }

                if (!ended) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
        }

        // What to print: this run's files, or all a reports directory holds.
        std::vector<std::string> outs;
        std::vector<std::string> errs;

        if (reports.empty()) {
                for (const Run &run : runs) {
                        outs.push_back(run.out);
                        errs.push_back(run.err);
                }
        } else {
                std::error_code ec;

                for (llvm::sys::fs::directory_iterator it(reports, ec), end;
                     it != end && !ec; it.increment(ec)) {
                        llvm::StringRef path(it->path());

                        if (path.ends_with(".out")) {
                                outs.push_back(path.str());
                        } else if (path.ends_with(".err")) {
                                errs.push_back(path.str());
                        } else if (path.ends_with(".code")) {
                                auto text = llvm::MemoryBuffer::getFile(path);
                                int code = 0;

                                if (text && !(*text)->getBuffer().trim().getAsInteger(10, code) &&
                                    code != 0 && result == 0) {
                                        result = code;
                                }
                        }
                }

                std::sort(outs.begin(), outs.end());
                std::sort(errs.begin(), errs.end());
        }

        // A diagnostic runs from its warning or error line to the next one.
        std::set<std::string> printed;

        for (const std::string &out : outs) {
                if (auto text = llvm::MemoryBuffer::getFile(out)) {
                        llvm::StringRef rest = (*text)->getBuffer();
                        std::string block;

                        while (!rest.empty()) {
                                auto [line, after] = rest.split('\n');
                                bool starts = !line.starts_with(" ") &&
                                              (line.contains(": warning: ") ||
                                               line.contains(": error: "));

                                if (starts && printed.insert(block).second) {
                                        llvm::outs() << block;
                                }

                                if (starts) {
                                        block.clear();
                                }

                                block += line.str() + "\n";
                                rest = after;
                        }

                        if (printed.insert(block).second) {
                                llvm::outs() << block;
                        }
                }
        }

        for (const std::string &err : errs) {
                if (auto text = llvm::MemoryBuffer::getFile(err)) {
                        llvm::errs() << (*text)->getBuffer();
                }
        }

        if (reports.empty()) {
                for (const Run &run : runs) {
                        (void)llvm::sys::fs::remove(run.out);
                        (void)llvm::sys::fs::remove(run.err);
                }
        }

        return result;
}

int main(int argc, const char **argv)
{
        // `--merge-suggestions=dir [--export-fixes=file]`
        std::string merge;
        std::string fixes;
        unsigned jobs = 0;

        for (int i = 1; i < argc; i++) {
                llvm::StringRef a(argv[i]);

                if (a == "--") {
                        break;
                } else if (a.consume_front("--merge-suggestions=")) {
                        merge = a.str();
                } else if (a.consume_front("--export-fixes=")) {
                        fixes = a.str();
                } else if (a == "-j" && i + 1 < argc) {
                        (void)llvm::StringRef(argv[i + 1]).getAsInteger(10, jobs);
                } else if (a.consume_front("-j")) {
                        (void)a.getAsInteger(10, jobs);
                }
        }

        if (!merge.empty()) {
                return region_tidy::mergeSuggestions(merge, fixes);
        }

        if (jobs > 0) {
                return parallel(argc, argv, jobs);
        }

        return clang::tidy::clangTidyMain(argc, argv);
}
