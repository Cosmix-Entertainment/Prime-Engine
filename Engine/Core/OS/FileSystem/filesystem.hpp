#pragma once

#include <cstdint>
#include <string>
#include <vector>

// ===========================================================================
// Engine/Core/OS/FileSystem/filesystem.hpp - reading and inspecting files
// ===========================================================================
//
// PLATFORM AGNOSTIC ON PURPOSE
// ----------------------------
// Every function here is implemented with <filesystem> and standard streams,
// which are standard C++ - the same code runs on Windows, Linux and macOS with
// no #ifdefs and no OS-specific calls. Path handling, separators, drive
// letters, case sensitivity and permissions are all std::filesystem's problem,
// not ours.
//
// WHY BAKE THIS IN NOW RATHER THAN LATER
// -------------------------------------
// Two reasons, and both are about not repainting later:
//
//   1. A path is not a string. On Windows `C:\assets\model.obj` and on Linux
//      `/assets/model.obj` are the same idea written differently. Code that
//      concatenates strings with "/" is wrong on Windows, and finding every
//      such place later is a chore. Starting with a Path type means the
//      separator question is never asked again.
//
//   2. An editor needs a real filesystem API. A file browser, a project
//      folder, asset import, "save scene as", drag-and-drop - all of them are
//      directory listing, extension matching and path joining. If the only
//      thing the engine can do is readTextFile, an editor has to grow its own
//      filesystem code beside this one, and then there are two.
//
// WHY SO SMALL ANYWAY
// ------------------
// Small is not the same as thin. These functions are the ones an engine and an
// editor actually need today:
//   - read a whole file
//   - ask whether a path exists, and what kind of thing it is
//   - split a path into folder / name / extension
//   - join two paths correctly on any platform
//   - list a directory
//
// No open/read/close handle objects (nothing streams yet), no exceptions (a
// missing file is a normal condition, not a crash), no write functions (nothing
// writes yet - when saving arrives it goes here deliberately).
//
// ERRORS ARE RETURN VALUES, NEVER THROWS
// -------------------------------------
// Every function takes a failure path that returns a plain value: an empty
// string, false, an empty vector. Callers must check - and the empty value is
// the honest answer for "nothing was read" / "nothing was there", because an
// empty file is also a legitimate thing to load. fileExists() and isDirectory()
// exist precisely so "empty" and "missing" can be told apart.

namespace Prime::FileSystem {

    // -----------------------------------------------------------------------
    // Paths
    // -----------------------------------------------------------------------

    // A filesystem path, stored in the form this platform uses.
    //
    // WHY A TYPE AND NOT A std::string: it carries the knowledge of how to
    // join, split and compare paths without any caller having to think about
    // separators. Everything below takes and returns Path so a path never
    // decays back into a string and gets concatenated by hand.
    class Path {
        public:
            // Empty path.
            Path() {}

            // From a string. Separators inside it are normalised by the
            // platform's own rules.
            Path(const std::string& text);
            Path(const char* text);

            // The path as a string, in this platform's form.
            const std::string& str() const { return text; }

            bool empty() const { return text.empty(); }

            // The last component: "model.obj" for "assets/meshes/model.obj".
            std::string filename() const;

            // The filename without its extension: "model".
            std::string stem() const;

            // The extension INCLUDING the dot: ".obj". Empty when there is
            // none. Kept with the dot so callers can compare ".obj" directly
            // and log it as it appears in the path.
            std::string extension() const;

            // Everything before the last component: "assets/meshes".
            // Empty for a bare filename.
            std::string parent() const;

            // This path with `other` appended, using the correct separator for
            // the platform. This is the ONLY correct way to build a path.
            //
            //     Path("assets") / "meshes" / "model.obj"
            //
            // operator/ is the same operator std::filesystem uses, chosen so
            // the intent is obvious at the call site.
            Path operator/(const Path& other) const;
            Path operator/(const char* other) const;

            bool operator==(const Path& other) const { return text == other.text; }
            bool operator!=(const Path& other) const { return !(*this == other); }

        private:
            std::string text;
    };

    // -----------------------------------------------------------------------
    // Reading
    // -----------------------------------------------------------------------

    // Read the whole file at `path` into a string.
    //
    // Returns an EMPTY STRING when the file cannot be opened (missing, a
    // directory, no permission). Use fileExists() to tell an empty file from a
    // missing one when that matters.
    //
    // Binary-safe: bytes are copied unchanged, so this works for model files
    // and shaders as well as text.
    std::string readTextFile(const Path& path);

    // -----------------------------------------------------------------------
    // Writing
    // -----------------------------------------------------------------------

    // Write `contents` to `path`, replacing anything already there.
    //
    // Returns false when the file cannot be opened for writing - a missing
    // parent directory, no permission, or a path that names a directory.
    //
    // WHY THIS IS THE COUNTERPART TO readTextFile AND NOT A SEPARATE LAYER:
    // a scene saver needs to write what the reader can read back. Keeping both
    // in the same file means the two cannot drift - a writer that emitted
    // something the reader could not parse would be a bug nobody notices until
    // a save is loaded.
    //
    // Binary-safe, like readTextFile: bytes are written unchanged.
    //
    // DOES NOT CREATE PARENT DIRECTORIES. A missing directory is reported as a
    // failure rather than silently invented, because a typo in a path should
    // say so rather than scatter folders around the working directory.
    bool writeTextFile(const Path& path, const std::string& contents);

    // -----------------------------------------------------------------------
    // Asking about a path
    // -----------------------------------------------------------------------

    // True if `path` names a REGULAR FILE. A directory, a device or a path that
    // does not exist all return false.
    //
    // This is deliberately narrower than "does something exist here": every
    // caller of this function means "can I read this as a file", and a
    // directory answering true would make a caller parse an empty string and
    // report "invalid data" instead of "not found".
    bool fileExists(const Path& path);

    // True if `path` names a DIRECTORY.
    bool isDirectory(const Path& path);

    // Size of the file in bytes, or 0 when it cannot be read.
    //
    // 0 is also a legitimate answer for an empty file, so use fileExists() as
    // well when the distinction matters.
    uint64_t fileSize(const Path& path);

    // -----------------------------------------------------------------------
    // Directories
    // -----------------------------------------------------------------------

    // The entries directly inside `path`, as full paths, sorted by name so the
    // result is stable across runs and platforms.
    //
    // Returns an EMPTY VECTOR when `path` is not a directory or cannot be
    // listed. Files and directories are both included - use isDirectory() on
    // each entry to tell them apart.
    //
    // Not recursive: listing a directory tree in one call invites callers to
    // forget how deep they are. A recursive walk is a decision for the caller.
    std::vector<Path> listDirectory(const Path& path);

    // -----------------------------------------------------------------------
    // Joining and normalising
    // -----------------------------------------------------------------------

    // A path made absolute against the current working directory.
    //
    // The engine's working directory is wherever the binary was launched from,
    // which is not something a caller can know. Absolute paths make log lines
    // and error messages unambiguous, and make "the file was not found" easy to
    // diagnose instead of a guessing game.
    Path absolute(const Path& path);

    // The path with "." and ".." resolved and separators normalised.
    //
    // "assets/meshes/../meshes/model.obj" becomes "assets/meshes/model.obj".
    Path normalise(const Path& path);

}
