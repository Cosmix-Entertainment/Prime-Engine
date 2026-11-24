#include "filesystem.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

// <filesystem> is the standard C++ library's portable filesystem layer: the
// same code runs on Windows, Linux and macOS, and it owns every platform
// difference (separators, drive letters, permissions, case sensitivity).
// Nothing in this file calls a POSIX or Win32 function.
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace Prime::FileSystem {

    // -----------------------------------------------------------------------
    // Path
    // -----------------------------------------------------------------------
    //
    // Path is a thin wrapper over std::filesystem::path. It exists so callers
    // never touch std::filesystem directly: if this engine ever needs a
    // different implementation (a virtual filesystem inside an archive, say),
    // only this file changes and every caller is untouched.

    Path::Path(const std::string& text) : text(fs::path(text).string()) {}
    Path::Path(const char* text) : text(text != nullptr ? fs::path(text).string() : std::string()) {}

    std::string Path::filename() const {
        return fs::path(text).filename().string();
    }

    std::string Path::stem() const {
        return fs::path(text).stem().string();
    }

    std::string Path::extension() const {
        // std::filesystem already returns the dot as part of the extension
        // (".obj"), which is the form callers want to compare and log.
        return fs::path(text).extension().string();
    }

    std::string Path::parent() const {
        return fs::path(text).parent_path().string();
    }

    Path Path::operator/(const Path& other) const {
        // fs::path's operator/ inserts the correct separator for this platform
        // and does not add one when `other` is absolute. Doing this by hand
        // with "/" is what breaks on Windows.
        return Path((fs::path(text) / fs::path(other.text)).string());
    }

    Path Path::operator/(const char* other) const {
        return *this / Path(other);
    }

    // -----------------------------------------------------------------------
    // Reading
    // -----------------------------------------------------------------------

    std::string readTextFile(const Path& path) {
        std::ifstream file(path.str(), std::ios::binary);

        // Every failure to open - missing file, a directory, no permission -
        // lands here. An empty string is the honest answer: nothing was read.
        if (!file.is_open()) return std::string();

        // One bulk read rather than line by line: an .obj has thousands of
        // lines and a shader can be a single line, and one read handles both
        // without deciding anything about the format.
        std::ostringstream contents;
        contents << file.rdbuf();
        return contents.str();
    }

    // -----------------------------------------------------------------------
    // Writing
    // -----------------------------------------------------------------------

    bool writeTextFile(const Path& path, const std::string& contents) {
        // TRUNC FIRST, deliberately: opening for output replaces whatever was
        // there. A shorter new file must not leave the tail of an older, longer
        // one behind - which is exactly what happens if you open in append mode
        // and forget to truncate.
        std::ofstream file(path.str(), std::ios::binary | std::ios::trunc);

        if (!file.is_open()) {
            // Missing parent directory, no permission, or the path names a
            // directory. All the same answer: nothing was written.
            return false;
        }

        file.write(contents.data(), (std::streamsize)contents.size());

        // CHECK THE STREAM, NOT JUST is_open(). A disk that filled up during
        // the write leaves a truncated file, and is_open() still says yes -
        // reporting success there would hand back a scene file missing its
        // last nodes.
        return file.good();
    }

    // -----------------------------------------------------------------------
    // Asking about a path
    // -----------------------------------------------------------------------
    //
    // Every call below passes an error_code instead of letting std::filesystem
    // throw. A missing file is a normal condition in an engine - a texture that
    // is not there yet, an asset being imported - so it must not unwind the
    // stack. std::filesystem's default behaviour IS to throw, which is why
    // every call here is the error_code overload.

    bool fileExists(const Path& path) {
        std::error_code ec;
        // is_regular_file, not exists: a directory would otherwise answer true,
        // and a caller doing `if (fileExists(p)) parse(readTextFile(p));` would
        // then parse an empty string and report "invalid data" instead of
        // "not found".
        return fs::is_regular_file(path.str(), ec);
    }

    bool isDirectory(const Path& path) {
        std::error_code ec;
        return fs::is_directory(path.str(), ec);
    }

    uint64_t fileSize(const Path& path) {
        std::error_code ec;
        auto size = fs::file_size(path.str(), ec);
        if (ec) return 0;
        return static_cast<uint64_t>(size);
    }

    // -----------------------------------------------------------------------
    // Directories
    // -----------------------------------------------------------------------

    std::vector<Path> listDirectory(const Path& path) {
        std::vector<Path> entries;

        std::error_code ec;
        if (!fs::is_directory(path.str(), ec)) return entries;

        // directory_iterator walks ONE level. An error during the walk (a
        // permission denied on one entry, say) stops it rather than throwing -
        // returning whatever was collected so far is more useful than nothing.
        for (const auto& entry : fs::directory_iterator(path.str(), ec)) {
            if (ec) break;
            entries.push_back(Path(entry.path().string()));
        }

        // Sorted so two runs on the same directory agree, and so the order does
        // not depend on the underlying OS's directory layout.
        std::sort(entries.begin(), entries.end(),
                  [](const Path& a, const Path& b) { return a.str() < b.str(); });

        return entries;
    }

    // -----------------------------------------------------------------------
    // Joining and normalising
    // -----------------------------------------------------------------------

    Path absolute(const Path& path) {
        std::error_code ec;
        auto result = fs::absolute(path.str(), ec);
        if (ec) return path;   // best effort: hand back what we were given
        return Path(result.string());
    }

    Path normalise(const Path& path) {
        std::error_code ec;
        // lexically_normal works on the TEXT, so it resolves ".." without
        // touching the disk. That means it works for paths that do not exist
        // yet, which matters for building an output path before creating it.
        return Path(fs::path(path.str()).lexically_normal().string());
    }

}
