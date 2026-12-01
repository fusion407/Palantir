#include "core/sources.h"

#include <algorithm>

#include "core/ffgl_meta.h"
#include "core/graph.h"
#include "core/isf_meta.h"

namespace palantir::core {

bool isGraphFile(const std::filesystem::path& p) { return p.extension() == ".pgraph"; }

bool sourceParams(const std::filesystem::path& path, Composition& c, std::vector<Param>& out, bool requireEffect,
                  std::string& error, std::string* displayName) {
  out.clear();
  if (path.extension() == ".dll") {
    FfglInfo info;
    if (!queryFfgl(path, info, error)) return false;
    if (requireEffect && info.type != ffgl::FF_EFFECT) { error = "not an effect plugin"; return false; }
    if (displayName && !info.name.empty()) *displayName = info.name;
    out = paramsFromFfgl(info, c);
    return true;
  }
  if (isGraphFile(path)) {
    graph::Graph g;
    if (!graph::loadGraph(path, g, error)) return false;
    if (requireEffect && !g.isEffect()) { error = "graph has no Input node, so it is not an effect"; return false; }
    for (auto& e : graph::exposedParams(g)) {
      Param p = makeFloatParam(c.newId(), e.name, e.name, std::clamp(e.def, std::min(e.min, e.max), std::max(e.min, e.max)),
                               e.min, e.max);
      out.push_back(std::move(p));
    }
    return true;
  }
  IsfMeta meta;
  if (!parseIsf(path, meta, error)) return false;
  if (requireEffect && !meta.isEffect) { error = "shader has no inputImage, so it is not an effect"; return false; }
  out = paramsFromIsf(meta, c);
  return true;
}

bool refreshParams(const std::filesystem::path& path, Composition& c, std::vector<Param>& params, std::string& error) {
  std::vector<Param> fresh;
  if (!sourceParams(path, c, fresh, false, error)) return false;
  for (auto& p : fresh)
    for (auto& old : params)
      if (old.name == p.name && old.type == p.type) {
        const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
        p.id = old.id;  // keeps MIDI/OSC mappings that target the param id
        for (int i = 0; i < 4; ++i) p.value[i] = p.type == ParamType::Float ? std::clamp(old.value[i], lo, hi) : old.value[i];
        p.phase = old.phase;
        p.phase.from = std::clamp(p.phase.from, lo, hi);
        p.phase.to = std::clamp(p.phase.to, lo, hi);
        break;
      }
  params = std::move(fresh);
  return true;
}

}  // namespace palantir::core
