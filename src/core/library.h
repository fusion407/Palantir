// Adding files to the library folders.
#pragma once

#include <filesystem>
#include <string>

namespace palantir::core {

// Copies `src` into folder `dir` (created if needed). The copy is written under a temporary
// ".part" name and renamed when complete, so a half-copied file never shows in the library.
// A file of the same name and size already there counts as present (nothing is copied); a
// different file of the same name gets " (2)", " (3)", ... added. Returns the file in the
// library (empty on failure) and a message for the user.
std::filesystem::path importIntoFolder(const std::filesystem::path& src, const std::filesystem::path& dir,
                                       std::string& message, bool* copied = nullptr);

// Makes folder `name` inside `parent`. The name may not contain path separators or
// characters Windows refuses, and may not exist already. Returns the folder (empty on failure).
std::filesystem::path createLibraryFolder(const std::filesystem::path& parent, const std::string& name, std::string& message);

// Moves file `src` into folder `dir` (keeping its name). Refuses to overwrite a file there.
// Returns the new path (empty on failure).
std::filesystem::path moveIntoFolder(const std::filesystem::path& src, const std::filesystem::path& dir, std::string& message);

// Removes `dir` if it is empty. False with a message otherwise.
bool removeEmptyFolder(const std::filesystem::path& dir, std::string& message);

}  // namespace palantir::core
