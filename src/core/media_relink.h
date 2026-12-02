// Missing media: finding files a composition refers to that are not on disk,
// and relinking them (a show moved to another machine, a renamed drive).
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/model.h"

namespace palantir::core {

struct MissingFile {
  std::filesystem::path path;
  int clips = 0, effects = 0;  // how many use it
  std::vector<std::filesystem::path> graphs;  // node graphs (.pgraph) whose nodes use it
};

// Every file a clip (generator, movie) or effect (ISF, FFGL, graph) uses that does not
// exist, across all decks, held clips and effect chains, and the pictures and sub-graphs
// used inside the node graphs they use (recursively). Sorted by path.
std::vector<MissingFile> findMissingMedia(const Composition& c);

// Looks for missing files by name under `folder` (recursively, case-insensitive),
// scanning at most `maxEntries` directory entries. When a name occurs more than
// once, the candidate whose parent folders also match the old path wins. Once a
// file is found, files from the same old folder are tried next to it first.
std::map<std::filesystem::path, std::filesystem::path> searchFolder(const std::vector<std::filesystem::path>& missing,
                                                                    const std::filesystem::path& folder,
                                                                    size_t maxEntries = 200000);

// Rewrites paths (old -> new) in clips and effects everywhere. Returns how many were changed.
int relinkMedia(Composition& c, const std::map<std::filesystem::path, std::filesystem::path>& map);

// Rewrites file references inside the node graphs the composition uses (images, sub-graphs),
// saving each changed .pgraph file. This changes files on disk and is not undoable.
// Returns how many node references were changed; `error` gets the first save failure.
int relinkGraphFiles(const Composition& c, const std::map<std::filesystem::path, std::filesystem::path>& map,
                     std::string* error = nullptr);

// Calls fn(Clip&) for every clip: grid clips of the active deck, held clips, inactive decks.
void forEachClip(Composition& c, const std::function<void(Clip&)>& fn);

}  // namespace palantir::core
