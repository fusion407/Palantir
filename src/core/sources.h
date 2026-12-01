// Parameters of generator / effect source files, by kind:
//   .fs / .isf  ISF shader         (INPUTS)
//   .dll        FFGL 2 plugin      (plugin parameters)
//   .pgraph     node graph         (Param nodes)
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/model.h"

namespace palantir::core {

bool isGraphFile(const std::filesystem::path& p);

// Builds fresh params (new ids) for `path`. With `requireEffect`, fails unless
// the source is an effect. `displayName` (optional) receives the plugin's own name, if any.
bool sourceParams(const std::filesystem::path& path, Composition& c, std::vector<Param>& out, bool requireEffect,
                  std::string& error, std::string* displayName = nullptr);

// Rebuilds `params` for `path`, keeping the value and modulation of params whose
// name still exists (used after a source file was edited).
bool refreshParams(const std::filesystem::path& path, Composition& c, std::vector<Param>& params, std::string& error);

}  // namespace palantir::core
