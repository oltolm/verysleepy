#include "Project.h"

#include <algorithm>
#include <cctype>

using namespace clang;

namespace region_tidy {

std::string normalizedPath(StringRef path)
{
        std::string out = path.str();

        std::replace(out.begin(), out.end(), '\\', '/');

#ifdef _WIN32
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
                return (char)std::tolower(c);
        });
#endif

        while (out.size() > 1 && out.back() == '/') {
                out.pop_back();
        }

        return out;
}

std::string pathOf(const SourceManager &sm, SourceLocation loc)
{
        std::string path = sm.getFilename(loc).str();

        if (auto ref = sm.getFileEntryRefForID(sm.getFileID(loc))) {
                StringRef real = ref->getFileEntry().tryGetRealPathName();

                if (!real.empty()) {
                        path = real.str();
                }
        }

        std::replace(path.begin(), path.end(), '\\', '/');
        return path;
}

static bool within(StringRef path, StringRef root)
{
        return path == root ||
               (path.starts_with(root) && path.size() > root.size() &&
                path[root.size()] == '/');
}

bool inProject(const SourceManager &sm, SourceLocation loc,
               const std::string &root, const std::string &vendor)
{
        std::string file = normalizedPath(sm.getFilename(sm.getSpellingLoc(loc)));

        return !root.empty() && within(file, root) &&
               !within(file, root + "/" + vendor);
}

} // namespace region_tidy
