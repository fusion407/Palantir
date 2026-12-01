// Composition files (.palantir, JSON, versioned).
//
// Object ids are not stored; they are reassigned on load. Generator and effect
// parameters are rebuilt from the current ISF file and then saved values are
// applied by name, so a composition survives edits to its shaders. Media paths
// are stored both absolute and relative to the file; relative wins on load
// (so a project folder can be moved).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/model.h"

namespace palantir::core {

constexpr int kCompositionVersion = 1;

struct CompositionFile {
  Composition comp;
  double bpm = 120;
};

bool saveComposition(const CompositionFile& f, const std::filesystem::path& path, std::string& error);
// `warnings` lists recoverable problems (missing media, unknown fields).
bool loadComposition(const std::filesystem::path& path, CompositionFile& out, std::vector<std::string>& warnings,
                     std::string& error);

}  // namespace palantir::core
