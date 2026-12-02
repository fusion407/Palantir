#include "core/paths.h"

namespace palantir::core {
namespace {

void addEffects(std::vector<ParamRef>& out, const std::string& prefix, const std::vector<Effect>& fx) {
  for (size_t k = 0; k < fx.size(); ++k) {
    const std::string base = prefix + "effects/" + std::to_string(k + 1) + "/";
    out.push_back({base + "mix", &fx[k].mix});
    for (auto& p : fx[k].params) out.push_back({base + p.name, &p});
  }
}

}  // namespace

std::vector<ParamRef> listParams(const Composition& c) {
  std::vector<ParamRef> out;
  out.push_back({"composition/master", &c.master});
  out.push_back({"composition/crossfader", &c.crossfader});
  for (size_t g = 0; g < c.groups.size(); ++g) out.push_back({"groups/" + std::to_string(g + 1) + "/opacity", &c.groups[g].opacity});
  addEffects(out, "composition/", c.effects);
  for (size_t n = 0; n < c.layers.size(); ++n) {
    const Layer& l = c.layers[n];
    const std::string lp = "layers/" + std::to_string(n + 1) + "/";
    out.push_back({lp + "opacity", &l.opacity});
    out.push_back({lp + "volume", &l.volume});
    for (auto& p : l.blendParams) out.push_back({lp + "blend/" + p.name, &p});
    addEffects(out, lp, l.effects);
    for (size_t m = 0; m < l.clips.size(); ++m) {
      if (!l.clips[m]) continue;
      const Clip& clip = *l.clips[m];
      const std::string cp = lp + "clips/" + std::to_string(m + 1) + "/";
      out.push_back({cp + "speed", &clip.speed});
      if (clip.volume.id) out.push_back({cp + "volume", &clip.volume});
      for (auto& p : clip.params) out.push_back({cp + "params/" + p.name, &p});
      addEffects(out, cp, clip.effects);
    }
  }
  return out;
}

const Param* resolveParam(const Composition& c, std::string_view path) {
  for (auto& r : listParams(c))
    if (r.path == path) return r.param;
  return nullptr;
}

std::string pathOf(const Composition& c, uint64_t paramId) {
  for (auto& r : listParams(c))
    if (r.param->id == paramId) return r.path;
  return {};
}

}  // namespace palantir::core
