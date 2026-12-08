#pragma once

#include "clang-tidy/ClangTidyCheck.h"

#include <string>
#include <vector>

namespace region_tidy {

/// A pointer read after what it points into may have gone: a container's
/// storage, grown into new storage and the old left behind, or arena memory
/// rewound.
class StaleCheck : public clang::tidy::ClangTidyCheck {
      public:
        StaleCheck(llvm::StringRef name, clang::tidy::ClangTidyContext *context);

        void registerMatchers(clang::ast_matchers::MatchFinder *finder) override;
        void check(const clang::ast_matchers::MatchFinder::MatchResult &result)
                override;
        void storeOptions(clang::tidy::ClangTidyOptions::OptionMap &options)
                override;
        void onEndOfTranslationUnit() override;

      private:
        std::string projectRoot;
        std::string vendor; // VendorDirectory
        // RewindFunctions: `name:arena[:mark]` rewinds the arena its
        // argument at `arena` points to, to the mark at `mark` or all of it
        std::string rewindFunctions;
        // MarkFunctions: `name:arena` takes a mark on that argument's arena
        std::string markFunctions;
        // GivenDirectory, LearnedDirectory: as the regions check has them,
        // here what the project's exported functions do to the storage
        // their parameters point to
        std::string givenDirectory;
        std::string learnedDirectory;
        std::vector<const clang::FunctionDecl *> functions; // to follow
        clang::ASTContext *astContext = nullptr;
        const clang::SourceManager *sm = nullptr;
};

} // namespace region_tidy
