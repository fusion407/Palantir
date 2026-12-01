#include "core/isf_meta.h"

#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace palantir::core {
namespace {

IsfInputType parseType(const std::string& t) {
  if (t == "float") return IsfInputType::Float;
  if (t == "bool") return IsfInputType::Bool;
  if (t == "long") return IsfInputType::Long;
  if (t == "color") return IsfInputType::Color;
  if (t == "point2D") return IsfInputType::Point2D;
  if (t == "event") return IsfInputType::Event;
  if (t == "image") return IsfInputType::Image;
  return IsfInputType::Unsupported;
}

void readVec(const nlohmann::json& j, float* dst, int n) {
  if (j.is_boolean()) dst[0] = j.get<bool>() ? 1.f : 0.f;
  else if (j.is_number()) dst[0] = j.get<float>();
  else if (j.is_array())
    for (int i = 0; i < n && i < static_cast<int>(j.size()); ++i) dst[i] = j[i].get<float>();
}

}  // namespace

bool parseIsf(const std::filesystem::path& path, IsfMeta& out, std::string& error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) { error = "cannot open " + path.string(); return false; }
  std::stringstream ss;
  ss << f.rdbuf();
  const std::string text = ss.str();
  const auto open = text.find("/*");
  const auto close = open == std::string::npos ? std::string::npos : text.find("*/", open + 2);
  if (open == std::string::npos || close == std::string::npos) { error = "no ISF JSON header comment found"; return false; }

  IsfMeta m;
  try {
    const auto j = nlohmann::json::parse(text.substr(open + 2, close - open - 2));
    m.description = j.value("DESCRIPTION", "");
    if (j.contains("CATEGORIES"))
      for (auto& c : j["CATEGORIES"]) m.categories.push_back(c.get<std::string>());
    if (j.contains("PASSES") && j["PASSES"].size() > 1) { error = "multi-pass ISF not supported yet"; return false; }
    if (j.contains("INPUTS")) {
      for (auto& ij : j["INPUTS"]) {
        IsfInput in;
        in.name = ij.at("NAME").get<std::string>();
        in.label = ij.value("LABEL", in.name);
        in.type = parseType(ij.value("TYPE", ""));
        if (in.type == IsfInputType::Unsupported) {
          error = "input '" + in.name + "' has unsupported type '" + ij.value("TYPE", "") + "'";
          return false;
        }
        const int n = in.type == IsfInputType::Color ? 4 : in.type == IsfInputType::Point2D ? 2 : 1;
        if (in.type == IsfInputType::Color) for (int i = 0; i < 4; ++i) { in.max[i] = 1; in.def[i] = 1; }
        if (in.type == IsfInputType::Long && ij.contains("VALUES")) {
          in.min[0] = 0;
          in.max[0] = static_cast<float>(ij["VALUES"].size()) - 1;
        }
        if (ij.contains("DEFAULT")) readVec(ij["DEFAULT"], in.def, n);
        if (ij.contains("MIN")) readVec(ij["MIN"], in.min, n);
        if (ij.contains("MAX")) readVec(ij["MAX"], in.max, n);
        if (in.type == IsfInputType::Image && in.name == "inputImage") m.isEffect = true;
        m.inputs.push_back(std::move(in));
      }
    }
  } catch (const std::exception& e) {
    error = std::string("ISF JSON: ") + e.what();
    return false;
  }
  m.body = text.substr(close + 2);
  out = std::move(m);
  return true;
}

}  // namespace palantir::core
