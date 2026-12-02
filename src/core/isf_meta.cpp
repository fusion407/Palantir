#include "core/isf_meta.h"

#include <cctype>
#include <cmath>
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
  if (t == "audio") return IsfInputType::Audio;
  if (t == "audioFFT") return IsfInputType::AudioFFT;
  return IsfInputType::Unsupported;
}

void readVec(const nlohmann::json& j, float* dst, int n) {
  if (j.is_boolean()) dst[0] = j.get<bool>() ? 1.f : 0.f;
  else if (j.is_number()) dst[0] = j.get<float>();
  else if (j.is_array())
    for (int i = 0; i < n && i < static_cast<int>(j.size()); ++i) dst[i] = j[i].get<float>();
}

// Recursive-descent evaluator for size expressions.
struct ExprParser {
  const std::string& s;
  size_t i = 0;
  double W, H;
  bool ok = true;
  void ws() { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; }
  bool eat(char c) { ws(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
  double expr() {
    double v = term();
    for (;;) {
      if (eat('+')) v += term();
      else if (eat('-')) v -= term();
      else return v;
    }
  }
  double term() {
    double v = factor();
    for (;;) {
      if (eat('*')) v *= factor();
      else if (eat('/')) { const double d = factor(); v = d != 0 ? v / d : 0; }
      else return v;
    }
  }
  double factor() {
    ws();
    if (eat('-')) return -factor();
    if (eat('(')) { const double v = expr(); if (!eat(')')) ok = false; return v; }
    if (i < s.size() && s[i] == '$') {
      size_t j = i + 1;
      while (j < s.size() && std::isalpha(static_cast<unsigned char>(s[j]))) ++j;
      const std::string name = s.substr(i + 1, j - i - 1);
      i = j;
      if (name == "WIDTH") return W;
      if (name == "HEIGHT") return H;
      ok = false;
      return 0;
    }
    if (i < s.size() && std::isalpha(static_cast<unsigned char>(s[i]))) {
      size_t j = i;
      while (j < s.size() && std::isalpha(static_cast<unsigned char>(s[j]))) ++j;
      const std::string fn = s.substr(i, j - i);
      i = j;
      if (!eat('(')) { ok = false; return 0; }
      const double a = expr();
      double b = 0;
      const bool two = eat(',');
      if (two) b = expr();
      if (!eat(')')) ok = false;
      if (fn == "floor") return std::floor(a);
      if (fn == "ceil") return std::ceil(a);
      if (fn == "round") return std::round(a);
      if (fn == "abs") return std::abs(a);
      if (fn == "max" && two) return std::max(a, b);
      if (fn == "min" && two) return std::min(a, b);
      ok = false;
      return 0;
    }
    char* end = nullptr;
    const double v = std::strtod(s.c_str() + i, &end);
    if (end == s.c_str() + i) { ok = false; return 0; }
    i = static_cast<size_t>(end - s.c_str());
    return v;
  }
};

}  // namespace

double evalIsfExpr(const std::string& expr, double width, double height, double fallback) {
  if (expr.empty()) return fallback;
  ExprParser p{expr, 0, width, height};
  const double v = p.expr();
  p.ws();
  return p.ok && p.i == expr.size() && std::isfinite(v) ? v : fallback;
}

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
    if (j.contains("PASSES") && j["PASSES"].is_array()) {
      auto str = [](const nlohmann::json& v) { return v.is_string() ? v.get<std::string>() : v.is_number() ? std::to_string(v.get<double>()) : std::string(); };
      for (auto& jp : j["PASSES"]) {
        IsfPass p;
        p.target = jp.value("TARGET", "");
        p.persistent = jp.contains("PERSISTENT") && (jp["PERSISTENT"].is_boolean() ? jp["PERSISTENT"].get<bool>() : jp["PERSISTENT"].is_number() && jp["PERSISTENT"].get<double>() != 0);
        p.floatBuffer = jp.contains("FLOAT") && (jp["FLOAT"].is_boolean() ? jp["FLOAT"].get<bool>() : jp["FLOAT"].is_number() && jp["FLOAT"].get<double>() != 0);
        if (jp.contains("WIDTH")) p.width = str(jp["WIDTH"]);
        if (jp.contains("HEIGHT")) p.height = str(jp["HEIGHT"]);
        m.passes.push_back(std::move(p));
      }
    }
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
