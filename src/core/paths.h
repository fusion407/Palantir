// Stable, human-readable addresses for every parameter, e.g.
//   composition/master
//   composition/effects/1/amount
//   layers/2/opacity
//   layers/1/clips/3/speed
//   layers/1/clips/3/params/scale
//   layers/1/clips/3/effects/1/mix
// Indices are 1-based (like the column/layer numbers in the UI). Used by OSC
// and by controller mappings, so a mapping keeps working when the clip in a
// cell is replaced.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "core/model.h"

namespace palantir::core {

struct ParamRef {
  std::string path;
  const Param* param;
};

std::vector<ParamRef> listParams(const Composition& c);
const Param* resolveParam(const Composition& c, std::string_view path);
std::string pathOf(const Composition& c, uint64_t paramId);  // "" if not found

}  // namespace palantir::core
