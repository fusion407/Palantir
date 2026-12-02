// Native open/save dialogs (Win32 common dialogs; empty result on other
// platforms or when cancelled).
#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace palantir::ui {

// `filterName` like "Palantir composition", `extension` like "palantir" (no dot).
std::optional<std::filesystem::path> openFileDialog(const char* filterName, const char* extension);
// Picks a folder (the Explorer "Select Folder" dialog).
std::optional<std::filesystem::path> folderDialog(const char* title);
// Opens `path` (a folder) in Explorer.
void showInExplorer(const std::filesystem::path& path);
std::optional<std::filesystem::path> saveFileDialog(const char* filterName, const char* extension,
                                                    const std::filesystem::path& suggested);

}  // namespace palantir::ui
