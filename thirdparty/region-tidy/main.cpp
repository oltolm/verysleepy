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

#include <set>
#include <string>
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

// `-j N`: the source files dealt out to N runs of this program, whose output
// is printed when all have ended, each diagnostic once. Options give their
// value after '=', all but -p; what follows `--` goes to every run.
static int parallel(int argc, const char **argv, unsigned jobs)
{
        std::vector<llvm::StringRef> options;
        std::vector<llvm::StringRef> files;
        std::vector<llvm::StringRef> tail;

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
        jobs = std::min<size_t>(jobs, files.size());

        struct Run {
                llvm::sys::ProcessInfo process;
                llvm::SmallString<128> out;
                llvm::SmallString<128> err;
        };
        std::vector<Run> runs(jobs);
        int result = 0;

        for (unsigned j = 0; j < jobs; j++) {
                Run &run = runs[j];
                std::vector<llvm::StringRef> args{self};
                args.insert(args.end(), options.begin(), options.end());

                for (size_t f = j; f < files.size(); f += jobs) {
                        args.push_back(files[f]);
                }

                args.insert(args.end(), tail.begin(), tail.end());

                if (llvm::sys::fs::createTemporaryFile("region-tidy", "out", run.out) ||
                    llvm::sys::fs::createTemporaryFile("region-tidy", "err", run.err)) {
                        llvm::errs() << "region-tidy: cannot make a temporary file\n";
                        result = 1;
                        continue;
                }

                std::optional<llvm::StringRef> redirects[] = {
                        std::nullopt, run.out.str(), run.err.str()};
                std::string message;
                run.process = llvm::sys::ExecuteNoWait(self, args, std::nullopt,
                                                       redirects, 0, &message);

                if (run.process.Pid == llvm::sys::ProcessInfo::InvalidPid) {
                        llvm::errs() << "region-tidy: cannot run " << self << ": "
                                     << message << "\n";
                        result = 1;
                }
        }

        // A diagnostic runs from its warning or error line to the next one.
        std::set<std::string> printed;

        for (Run &run : runs) {
                if (run.process.Pid == llvm::sys::ProcessInfo::InvalidPid) {
                        continue;
                }

                int code = llvm::sys::Wait(run.process, std::nullopt).ReturnCode;

                if (code != 0 && result == 0) {
                        result = code > 0 ? code : 1;
                }

                if (auto text = llvm::MemoryBuffer::getFile(run.out)) {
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

                if (auto text = llvm::MemoryBuffer::getFile(run.err)) {
                        llvm::errs() << (*text)->getBuffer();
                }

                (void)llvm::sys::fs::remove(run.out);
                (void)llvm::sys::fs::remove(run.err);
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
