#pragma once

#include "clang/Basic/SourceManager.h"

#include <string>

namespace region_tidy {

/// A spelling path in one form, for comparing clang's paths with the root
/// CMake handed the check. Windows' filesystem is case-insensitive.
std::string normalizedPath(llvm::StringRef path);

/// The file a location is in, by its real path: every file that includes a
/// header names it alike.
std::string pathOf(const clang::SourceManager &sm, clang::SourceLocation loc);

/// Spelled beneath the checkout at `root`, and not beneath its `vendor`
/// directory: vendored sources are there, but not the project's code.
bool inProject(const clang::SourceManager &sm, clang::SourceLocation loc,
               const std::string &root, const std::string &vendor);

} // namespace region_tidy
