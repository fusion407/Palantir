// Composition files (.palantir, JSON, versioned).
//
// Object ids are not stored; they are reassigned on load. Generator and effect
// parameters are rebuilt from the current ISF file and then saved values are
// applied by name, so a composition survives edits to its shaders. Media paths
// are stored both absolute and relative to the file; relative wins on load
// (so a project folder can be moved).
#pragma once

#include <filesystem>

#include <nlohmann/json_fwd.hpp>
#include <string>
#include <vector>

#include "core/model.h"

namespace palantir::core {

constexpr int kCompositionVersion = 1;

struct CompositionFile {
  Composition comp;
  double bpm = 120;
};

// Advanced-output setup <-> JSON (also used by the REST API).
nlohmann::json outputToJson(const OutputSetup& o);
// Param modifier stacks (kinds by name, so files survive reordering of the enum).
nlohmann::json modifiersToJson(const std::vector<Modifier>& mods);
std::vector<Modifier> modifiersFromJson(const nlohmann::json& arr);
OutputSetup outputFromJson(const nlohmann::json& j);

bool saveComposition(const CompositionFile& f, const std::filesystem::path& path, std::string& error);
// `warnings` lists recoverable problems (missing media, unknown fields).
bool loadComposition(const std::filesystem::path& path, CompositionFile& out, std::vector<std::string>& warnings,
                     std::string& error);

}  // namespace palantir::core
