#pragma once

#include "clang-tidy/ClangTidyCheck.h"

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace region_tidy {

/// The stores seen into one unmarked field, keyed by where it is spelled:
/// each with the mark it would want.
struct FieldSuggestions {
        const clang::FieldDecl *field = nullptr;
        std::vector<std::pair<std::string, clang::SourceLocation>> stores;
};

using Suggestions = std::map<std::string, FieldSuggestions>;

/// What each parameter of a function only this file calls is given there,
/// by function and index: its call sites joined, in the callee's terms.
using Given = std::map<std::pair<const clang::FunctionDecl *, unsigned>,
                       std::string>;

/// A pointer stored where it can outlive what it points into (CODING 5).
class RegionCheck : public clang::tidy::ClangTidyCheck {
      public:
        RegionCheck(llvm::StringRef name, clang::tidy::ClangTidyContext *context);

        void registerMatchers(clang::ast_matchers::MatchFinder *finder) override;
        void check(const clang::ast_matchers::MatchFinder::MatchResult &result)
                override;
        void storeOptions(clang::tidy::ClangTidyOptions::OptionMap &options)
                override;
        void onEndOfTranslationUnit() override;

      private:
        std::string projectRoot;
        bool suggest; // Suggest: marks for unmarked fields, as fixes
        std::string inMark; // InMark: the spelling of an in-mark, {} the region
        std::string hostMark; // HostMark
        // SuggestionsDirectory: where each file's suggestions are written for
        // mergeSuggestions, not reported
        std::string suggestionsDirectory;
        // GivenDirectory: what each file's calls give the project's exported
        // functions, written there and read back by the next run
        std::string givenDirectory;
        // LearnedDirectory: where this run writes it, if not GivenDirectory
        std::string learnedDirectory;
        bool learnOnly; // LearnOnly: write what calls give, report nothing
        Suggestions suggestions;
        std::vector<const clang::FunctionDecl *> functions; // to walk
        clang::ASTContext *astContext = nullptr;
        const clang::SourceManager *sm = nullptr;
        clang::LangOptions langOpts;
};

/// A pointer or container field that does not say where it points.
class UnmarkedCheck : public clang::tidy::ClangTidyCheck {
      public:
        UnmarkedCheck(llvm::StringRef name,
                      clang::tidy::ClangTidyContext *context);

        void registerMatchers(clang::ast_matchers::MatchFinder *finder) override;
        void check(const clang::ast_matchers::MatchFinder::MatchResult &result)
                override;
        void storeOptions(clang::tidy::ClangTidyOptions::OptionMap &options)
                override;

      private:
        std::string projectRoot;
        std::set<std::string> seen;
};

/// The suggestions each file wrote to `dir`, merged by field and reported;
/// their marks written to `fixes` too, if named, as clang-apply-replacements
/// takes them.
int mergeSuggestions(const std::string &dir, const std::string &fixes);

} // namespace region_tidy
