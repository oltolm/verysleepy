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
// annotate. A direct invocation must pass both checks that option too.
//
// `regions` must stay clean, and `regions-unmarked` too: a new field
// says where it points, and every store into one must have known provenance.
// A mark on a parameter, local or function return expresses a boundary the
// checker cannot infer.

#include "RegionCheck.h"

#include "clang-tidy/ClangTidyModule.h"
#include "clang-tidy/tool/ClangTidyMain.h"

namespace region_tidy {

class Module : public clang::tidy::ClangTidyModule {
      public:
        void addCheckFactories(
                clang::tidy::ClangTidyCheckFactories &factories) override
        {
                factories.registerCheck<RegionCheck>("regions");
                factories.registerCheck<UnmarkedCheck>("regions-unmarked");
        }
};

} // namespace region_tidy

static clang::tidy::ClangTidyModuleRegistry::Add<region_tidy::Module>
        registered("regions-module", "Regions: where a pointer may point.");

int main(int argc, const char **argv)
{
        // `--merge-suggestions=dir [--export-fixes=file]`
        std::string merge;
        std::string fixes;

        for (int i = 1; i < argc; i++) {
                llvm::StringRef a(argv[i]);

                if (a.consume_front("--merge-suggestions=")) {
                        merge = a.str();
                } else if (a.consume_front("--export-fixes=")) {
                        fixes = a.str();
                }
        }

        if (!merge.empty()) {
                return region_tidy::mergeSuggestions(merge, fixes);
        }

        return clang::tidy::clangTidyMain(argc, argv);
}
