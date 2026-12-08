#pragma once

#include "clang-tidy/ClangTidyCheck.h"

#include <string>
#include <vector>

namespace region_tidy {

/// A pointer into a container's storage, read after the container may have
/// moved to new storage: grown, its items copied, the old left behind.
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
