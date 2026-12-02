#include "core/serialize.h"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>

#include "core/ffgl_meta.h"
#include "core/sources.h"

namespace palantir::core {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

// ---- params -------------------------------------------------------------------------

json phaseToJson(const PhaseSource& p) {
  return {{"kind", static_cast<int>(p.kind)}, {"shape", static_cast<int>(p.shape)}, {"seconds", p.seconds},
          {"beats", p.beats},                 {"band", static_cast<int>(p.band)},   {"gain", p.gain},
          {"threshold", p.threshold},         {"from", p.from},                     {"to", p.to},
          {"clipTime", p.clipTime},           {"hueBlend", p.hueBlend},
          {"fromV", p.fromV},                 {"toV", p.toV}};
}

void phaseFromJson(const json& j, PhaseSource& p) {
  p.kind = static_cast<PhaseKind>(std::clamp(j.value("kind", 0), 0, 3));
  p.shape = static_cast<Shape>(std::clamp(j.value("shape", 3), 0, static_cast<int>(Shape::Count) - 1));
  p.seconds = j.value("seconds", p.seconds);
  p.beats = j.value("beats", p.beats);
  p.band = static_cast<AudioBand>(std::clamp(j.value("band", 0), 0, kAudioBands - 1));
  p.gain = j.value("gain", p.gain);
  p.threshold = j.value("threshold", p.threshold);
  p.from = j.value("from", p.from);
  p.to = j.value("to", p.to);
  auto vec = [&](const char* key, std::array<float, 4>& v) {
    if (!j.contains(key) || !j[key].is_array()) return;
    for (size_t i = 0; i < 4 && i < j[key].size(); ++i) v[i] = j[key][i].get<float>();
  };
  p.clipTime = j.value("clipTime", false);
  p.hueBlend = j.value("hueBlend", false);
  vec("fromV", p.fromV);
  vec("toV", p.toV);
}

json modifiersToJsonImpl(const std::vector<Modifier>& mods) {
  json arr = json::array();
  for (auto& m : mods) {
    json j = {{"kind", modifierName(m.kind)}, {"enabled", m.enabled}, {"a", m.a}, {"b", m.b}, {"shape", static_cast<int>(m.shape)}};
    if (m.kind == ModifierKind::Expression) j["expr"] = m.expr;
    arr.push_back(std::move(j));
  }
  return arr;
}

std::vector<Modifier> modifiersFromJsonImpl(const json& arr) {
  std::vector<Modifier> out;
  if (!arr.is_array()) return out;
  for (auto& j : arr) {
    if (out.size() >= kMaxModifiers) break;
    const std::string kind = j.value("kind", "");
    int k = -1;
    for (int i = 0; i < static_cast<int>(ModifierKind::Count); ++i)
      if (kind == modifierName(static_cast<ModifierKind>(i))) k = i;
    if (k < 0) continue;  // unknown kind (a newer file): skip it
    Modifier m = makeModifier(static_cast<ModifierKind>(k));
    m.enabled = j.value("enabled", true);
    m.a = j.value("a", m.a);
    m.b = j.value("b", m.b);
    m.shape = static_cast<Shape>(std::clamp(j.value("shape", static_cast<int>(m.shape)), 0, static_cast<int>(Shape::Count) - 1));
    if (m.kind == ModifierKind::Expression) m.expr = j.value("expr", m.expr);
    out.push_back(m);
  }
  return out;
}

json paramToJson(const Param& p) {
  json j = {{"name", p.name}, {"value", {p.value[0], p.value[1], p.value[2], p.value[3]}}, {"phase", phaseToJson(p.phase)}};
  if (!p.modifiers.empty()) j["modifiers"] = modifiersToJsonImpl(p.modifiers);
  return j;
}

// Applies saved value + phase onto an existing param (matched by the caller).
void applyParam(const json& j, Param& p) {
  if (j.contains("value") && j["value"].is_array())
    for (size_t i = 0; i < 4 && i < j["value"].size(); ++i) p.value[i] = j["value"][i].get<float>();
  if (p.modulatable() || p.type == ParamType::Color || p.type == ParamType::Point2D) {
    const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
    if (p.modulatable()) p.value[0] = std::clamp(p.value[0], lo, hi);
  }
  if (j.contains("phase")) phaseFromJson(j["phase"], p.phase);
  if (j.contains("modifiers") && p.animatable()) p.modifiers = modifiersFromJsonImpl(j["modifiers"]);
}

void applyParamsByName(const json& arr, std::vector<Param>& params, std::vector<std::string>& warnings,
                       const std::string& owner) {
  if (!arr.is_array()) return;
  for (auto& jp : arr) {
    const std::string name = jp.value("name", "");
    bool found = false;
    for (auto& p : params)
      if (p.name == name) { applyParam(jp, p); found = true; break; }
    if (!found) warnings.push_back(owner + ": parameter '" + name + "' no longer exists");
  }
}

// ---- paths ----------------------------------------------------------------------------

// UTF-8 std::string (C++20 u8string would serialize as an array of numbers).
std::string utf8(const std::u8string& s) { return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }

json pathToJson(const fs::path& p, const fs::path& baseDir) {
  json j = {{"path", utf8(p.generic_u8string())}};
  std::error_code ec;
  const fs::path rel = fs::relative(p, baseDir, ec);
  if (!ec && !rel.empty()) j["relative"] = utf8(rel.generic_u8string());
  return j;
}

fs::path pathFromJson(const json& j, const fs::path& baseDir) {
  auto u8 = [](const std::string& s) { return fs::path(reinterpret_cast<const char8_t*>(s.c_str())); };
  if (j.contains("relative")) {
    const fs::path rel = baseDir / u8(j["relative"].get<std::string>());
    std::error_code ec;
    if (fs::exists(rel, ec)) return rel.lexically_normal();
  }
  return u8(j.value("path", ""));
}

// ---- effects ----------------------------------------------------------------------------

json effectsToJson(const std::vector<Effect>& fx, const fs::path& base) {
  json arr = json::array();
  for (auto& e : fx) {
    json params = json::array();
    for (auto& p : e.params) params.push_back(paramToJson(p));
    json je = {{"name", e.name}, {"bypassed", e.bypassed}, {"mix", paramToJson(e.mix)}, {"params", params}};
    je["source"] = pathToJson(e.path, base);
    arr.push_back(je);
  }
  return arr;
}

void effectsFromJson(const json& arr, std::vector<Effect>& out, Composition& c, const fs::path& base,
                     std::vector<std::string>& warnings) {
  if (!arr.is_array()) return;
  for (auto& je : arr) {
    Effect e;
    e.id = c.newId();
    e.name = je.value("name", "effect");
    e.path = je.contains("source") ? pathFromJson(je["source"], base) : fs::path();
    e.bypassed = je.value("bypassed", false);
    e.mix = makeFloatParam(c.newId(), "mix", "Mix", 1.f, 0.f, 1.f);
    if (je.contains("mix")) applyParam(je["mix"], e.mix);
    std::string err;
    if (!sourceParams(e.path, c, e.params, false, err)) warnings.push_back("effect '" + e.name + "': " + err);
    applyParamsByName(je.value("params", json::array()), e.params, warnings, "effect '" + e.name + "'");
    out.push_back(std::move(e));
  }
}

const char* kindName(SourceKind k) {
  switch (k) {
    case SourceKind::Generator: return "generator";
    case SourceKind::Movie: return "movie";
    case SourceKind::Spout: return "spout";
    case SourceKind::Ndi: return "ndi";
    case SourceKind::Camera: return "camera";
  }
  return "generator";
}

SourceKind kindFrom(const std::string& s) {
  if (s == "movie") return SourceKind::Movie;
  if (s == "spout") return SourceKind::Spout;
  if (s == "ndi") return SourceKind::Ndi;
  if (s == "camera") return SourceKind::Camera;
  return SourceKind::Generator;
}

json vec2Json(const Vec2& v) { return {v.x, v.y}; }
Vec2 vec2From(const json& j, Vec2 def) {
  return j.is_array() && j.size() == 2 ? Vec2{j[0].get<float>(), j[1].get<float>()} : def;
}

json clipToJson(const Clip& cl, const fs::path& base) {
  json params = json::array();
  for (auto& p : cl.params) params.push_back(paramToJson(p));
  json jc = {{"name", cl.name},
             {"kind", kindName(cl.source.kind)},
             {"speed", paramToJson(cl.speed)},
             {"volume", paramToJson(cl.volume)},
             {"reverse", cl.reverse},
             {"playMode", static_cast<int>(cl.playMode)},
             {"cues", {cl.cues[0], cl.cues[1], cl.cues[2], cl.cues[3]}},
             {"chaseTimecode", cl.chaseTimecode},
             {"chaseStart", formatTimecode(cl.chaseStart)},
             {"ownTransition", cl.ownTransition},
             {"transitionSeconds", cl.transitionSeconds},
             {"transitionStyle", static_cast<int>(cl.transitionStyle)},
             {"transitionPlugin", cl.transitionPlugin.empty() ? json(nullptr) : pathToJson(cl.transitionPlugin, base)},
             {"params", params},
             {"effects", effectsToJson(cl.effects, base)}};
  if (isLiveSource(cl.source.kind)) jc["sender"] = utf8(cl.source.path.u8string());
  else jc["source"] = pathToJson(cl.source.path, base);
  return jc;
}

Clip clipFromJson(const json& jc, Composition& c, const fs::path& base, std::vector<std::string>& warnings) {
  Clip cl;
  cl.id = c.newId();
  cl.name = jc.value("name", "clip");
  cl.source.kind = kindFrom(jc.value("kind", "generator"));
  if (isLiveSource(cl.source.kind)) {
    const std::string sender = jc.value("sender", "");
    cl.source.path = fs::path(reinterpret_cast<const char8_t*>(sender.c_str()));
  } else {
    cl.source.path = jc.contains("source") ? pathFromJson(jc["source"], base) : fs::path();
    std::error_code ec;
    if (!fs::exists(cl.source.path, ec)) warnings.push_back("missing media: " + cl.source.path.string());
  }
  cl.speed = makeFloatParam(c.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
  if (jc.contains("speed")) applyParam(jc["speed"], cl.speed);
  cl.volume = makeFloatParam(c.newId(), "volume", "Volume", 1.f, 0.f, 1.f);
  if (jc.contains("volume")) applyParam(jc["volume"], cl.volume);
  cl.reverse = jc.value("reverse", false);
  cl.playMode = static_cast<PlayMode>(std::clamp(jc.value("playMode", 0), 0, static_cast<int>(PlayMode::Count) - 1));
  if (jc.contains("cues") && jc["cues"].is_array())
    for (size_t q = 0; q < static_cast<size_t>(kCueSlots) && q < jc["cues"].size(); ++q) cl.cues[q] = jc["cues"][q].get<double>();
  cl.chaseTimecode = jc.value("chaseTimecode", false);
  cl.ownTransition = jc.value("ownTransition", false);
  cl.transitionSeconds = std::clamp(jc.value("transitionSeconds", 0.5f), 0.f, 30.f);
  cl.transitionStyle = static_cast<TransitionStyle>(std::clamp(jc.value("transitionStyle", 0), 0, static_cast<int>(TransitionStyle::Count) - 1));
  if (jc.contains("transitionPlugin") && jc["transitionPlugin"].is_object()) cl.transitionPlugin = pathFromJson(jc["transitionPlugin"], base);
  if (auto tc = parseTimecode(jc.value("chaseStart", "00:00:00:00"))) cl.chaseStart = *tc;
  else warnings.push_back("bad chase timecode '" + jc.value("chaseStart", "") + "' on clip " + cl.name);
  if (cl.source.kind == SourceKind::Generator) {
    std::string err;
    sourceParams(cl.source.path, c, cl.params, false, err);
  }
  applyParamsByName(jc.value("params", json::array()), cl.params, warnings, "clip '" + cl.name + "'");
  effectsFromJson(jc.value("effects", json::array()), cl.effects, c, base, warnings);
  return cl;
}

}  // namespace

json modifiersToJson(const std::vector<Modifier>& mods) { return modifiersToJsonImpl(mods); }
std::vector<Modifier> modifiersFromJson(const json& arr) { return modifiersFromJsonImpl(arr); }

json outputToJson(const OutputSetup& o) {
  json j = {{"screens", json::array()}, {"fixtures", json::array()}};
  for (auto& sc : o.screens) {
    json js = {{"id", sc.id}, {"name", sc.name}, {"enabled", sc.enabled}, {"width", sc.width}, {"height", sc.height},
               {"monitor", sc.monitor}, {"slices", json::array()}};
    for (auto& sl : sc.slices) {
      json pts = json::array();
      for (auto& p : sl.points) pts.push_back(vec2Json(p));
      js["slices"].push_back({{"id", sl.id}, {"name", sl.name}, {"enabled", sl.enabled}, {"sourceLayer", sl.sourceLayer}, {"sourceGroup", sl.sourceGroup},
                              {"input", {sl.inX, sl.inY, sl.inW, sl.inH}}, {"grid", {sl.gridCols, sl.gridRows}},
                              {"points", pts}, {"smooth", sl.smooth}, {"brightness", sl.brightness},
                              {"mask", [&] { json m = json::array(); for (auto& p : sl.mask) m.push_back(vec2Json(p)); return m; }()},
                              {"maskInvert", sl.maskInvert}, {"maskFeather", sl.maskFeather}, {"blackLevel", sl.blackLevel},
                              {"softEdge", {{"left", sl.edge.left}, {"right", sl.edge.right}, {"top", sl.edge.top},
                                            {"bottom", sl.edge.bottom}, {"power", sl.edge.power}, {"gamma", sl.edge.gamma}}}});
    }
    j["screens"].push_back(js);
  }
  for (auto& f : o.fixtures) {
    json jf = {{"id", f.id}, {"name", f.name}, {"enabled", f.enabled},
               {"protocol", f.protocol == DmxProtocol::Sacn ? "sacn" : "artnet"}, {"host", f.host},
               {"universe", f.universe}, {"startChannel", f.startChannel}, {"pixels", f.pixels},
               {"from", vec2Json(f.from)}, {"to", vec2Json(f.to)}, {"order", colorOrderName(f.order)},
               {"brightness", f.brightness}, {"layout", f.layout == LedLayout::Matrix ? "matrix" : "line"}};
    if (f.layout == LedLayout::Matrix) {
      jf["cols"] = f.cols;
      jf["rows"] = f.rows;
      jf["start"] = matrixStartName(f.start);
      jf["vertical"] = f.vertical;
      jf["snake"] = f.snake;
    }
    j["fixtures"].push_back(jf);
  }
  return j;
}

OutputSetup outputFromJson(const json& j) {
  OutputSetup o;
  for (auto& js : j.value("screens", json::array())) {
    Screen sc;
    sc.id = js.value("id", uint64_t{0});
    sc.name = js.value("name", sc.name);
    sc.enabled = js.value("enabled", true);
    sc.width = js.value("width", 1920);
    sc.height = js.value("height", 1080);
    sc.monitor = js.value("monitor", -1);
    for (auto& jl : js.value("slices", json::array())) {
      Slice sl;
      sl.id = jl.value("id", uint64_t{0});
      sl.name = jl.value("name", sl.name);
      sl.enabled = jl.value("enabled", true);
      sl.sourceLayer = jl.value("sourceLayer", -1);
      sl.sourceGroup = jl.value("sourceGroup", uint64_t{0});  // an id from the saved file; remapped on load
      if (jl.contains("input") && jl["input"].size() == 4) {
        sl.inX = jl["input"][0]; sl.inY = jl["input"][1]; sl.inW = jl["input"][2]; sl.inH = jl["input"][3];
      }
      int cols = 1, rows = 1;
      if (jl.contains("grid") && jl["grid"].size() == 2) { cols = jl["grid"][0]; rows = jl["grid"][1]; }
      resetWarp(sl, cols, rows);
      const auto pts = jl.value("points", json::array());
      if (pts.size() == sl.points.size())
        for (size_t i = 0; i < pts.size(); ++i) sl.points[i] = vec2From(pts[i], sl.points[i]);
      sl.smooth = jl.value("smooth", false);
      for (auto& mp : jl.value("mask", json::array())) if (sl.mask.size() < kMaxMaskPoints) sl.mask.push_back(vec2From(mp, {}));
      sl.maskInvert = jl.value("maskInvert", false);
      sl.maskFeather = std::clamp(jl.value("maskFeather", 0.f), 0.f, 0.5f);
      sl.blackLevel = std::clamp(jl.value("blackLevel", 0.f), 0.f, 0.5f);
      sl.brightness = jl.value("brightness", 1.f);
      if (jl.contains("softEdge")) {
        const auto& e = jl["softEdge"];
        sl.edge.left = e.value("left", 0.f); sl.edge.right = e.value("right", 0.f);
        sl.edge.top = e.value("top", 0.f); sl.edge.bottom = e.value("bottom", 0.f);
        sl.edge.power = e.value("power", 2.f); sl.edge.gamma = e.value("gamma", 2.2f);
      }
      sc.slices.push_back(std::move(sl));
    }
    o.screens.push_back(std::move(sc));
  }
  for (auto& jf : j.value("fixtures", json::array())) {
    LedFixture f;
    f.id = jf.value("id", uint64_t{0});
    f.name = jf.value("name", f.name);
    f.enabled = jf.value("enabled", true);
    f.protocol = jf.value("protocol", "artnet") == "sacn" ? DmxProtocol::Sacn : DmxProtocol::ArtNet;
    f.host = jf.value("host", f.host);
    f.universe = jf.value("universe", 0);
    f.startChannel = jf.value("startChannel", 1);
    f.pixels = jf.value("pixels", 60);
    f.from = vec2From(jf.value("from", json()), f.from);
    f.to = vec2From(jf.value("to", json()), f.to);
    const std::string order = jf.value("order", "RGB");
    for (int i = 0; i < static_cast<int>(ColorOrder::Count); ++i)
      if (order == colorOrderName(static_cast<ColorOrder>(i))) f.order = static_cast<ColorOrder>(i);
    f.brightness = jf.value("brightness", 1.f);
    f.layout = jf.value("layout", "line") == "matrix" ? LedLayout::Matrix : LedLayout::Line;
    f.cols = std::clamp(jf.value("cols", 16), 1, 256);
    f.rows = std::clamp(jf.value("rows", 16), 1, 256);
    const std::string start = jf.value("start", "top-left");
    for (int i = 0; i < static_cast<int>(MatrixStart::Count); ++i)
      if (start == matrixStartName(static_cast<MatrixStart>(i))) f.start = static_cast<MatrixStart>(i);
    f.vertical = jf.value("vertical", false);
    f.snake = jf.value("snake", true);
    o.fixtures.push_back(f);
  }
  return o;
}

bool saveComposition(const CompositionFile& f, const fs::path& path, std::string& error) {
  const Composition& c = f.comp;
  const fs::path base = fs::absolute(path).parent_path();
  json j;
  j["format"] = "palantir-composition";
  j["version"] = kCompositionVersion;
  j["name"] = c.name;
  j["width"] = c.width;
  j["height"] = c.height;
  j["bpm"] = f.bpm;
  j["quantize"] = static_cast<int>(c.quantize);
  j["master"] = paramToJson(c.master);
  j["crossfader"] = paramToJson(c.crossfader);
  j["crossfadeCurve"] = static_cast<int>(c.crossfadeCurve);
  j["groups"] = json::array();
  for (auto& g : c.groups) j["groups"].push_back({{"id", g.id}, {"name", g.name}, {"opacity", paramToJson(g.opacity)}, {"bypassed", g.bypassed}});
  j["effects"] = effectsToJson(c.effects, base);
  if (!c.output.empty()) j["output"] = outputToJson(c.output);
  j["columns"] = json::array();
  for (auto& col : c.columns) j["columns"].push_back({{"name", col.name}});
  // Decks: the active deck's grid is "columns"/"layers[].clips"; others are stored here by layer index.
  j["timecodeCues"] = json::array();
  for (auto& cue : c.timecodeCues) j["timecodeCues"].push_back({{"at", formatTimecode(cue.at)}, {"column", cue.column}, {"name", cue.name}});
  j["activeDeck"] = c.activeDeck;
  j["decks"] = json::array();
  for (size_t d = 0; d < c.decks.size(); ++d) {
    const Deck& dk = c.decks[d];
    json jd = {{"name", dk.name}};
    if (static_cast<int>(d) != c.activeDeck) {
      jd["columns"] = json::array();
      for (auto& col : dk.columns) jd["columns"].push_back(col.name);
      jd["layers"] = json::array();
      for (auto& l : c.layers) {
        json clips = json::array();
        if (auto it = dk.clips.find(l.id); it != dk.clips.end())
          for (auto& slot : it->second) clips.push_back(slot ? clipToJson(*slot, base) : json(nullptr));
        jd["layers"].push_back(clips);
      }
    }
    j["decks"].push_back(jd);
  }
  j["layers"] = json::array();
  for (auto& l : c.layers) {
    json jl = {{"name", l.name},
               {"opacity", paramToJson(l.opacity)},
               {"volume", paramToJson(l.volume)},
               {"blend", static_cast<int>(l.blend)},
               {"blendPlugin", l.blendPlugin.empty() ? json(nullptr) : pathToJson(l.blendPlugin, base)},
               {"transitionPlugin", l.transitionPlugin.empty() ? json(nullptr) : pathToJson(l.transitionPlugin, base)},
               {"blendParams", [&] { json a = json::array(); for (auto& p : l.blendParams) a.push_back(paramToJson(p)); return a; }()},
               {"bypassed", l.bypassed},
               {"solo", l.solo},
               {"crossfade", static_cast<int>(l.crossfade)},
               {"group", [&] { for (size_t g = 0; g < c.groups.size(); ++g) if (c.groups[g].id == l.group) return static_cast<int>(g); return -1; }()},
               {"transition", l.transitionSeconds},
               {"transitionStyle", static_cast<int>(l.transitionStyle)},
               {"autopilot", {{"mode", static_cast<int>(l.autopilot.mode)}, {"inBeats", l.autopilot.inBeats},
                              {"amount", l.autopilot.amount}}},
               {"effects", effectsToJson(l.effects, base)}};
    jl["clips"] = json::array();
    for (auto& slot : l.clips) jl["clips"].push_back(slot ? clipToJson(*slot, base) : json(nullptr));
    j["layers"].push_back(jl);
  }
  std::error_code ec;
  if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary);
  if (!out) { error = "cannot write " + path.string(); return false; }
  out << j.dump(2);
  return static_cast<bool>(out);
}

bool loadComposition(const fs::path& path, CompositionFile& out, std::vector<std::string>& warnings, std::string& error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) { error = "cannot open " + path.string(); return false; }
  const fs::path base = fs::absolute(path).parent_path();
  try {
    const json j = json::parse(in);
    if (j.value("format", "") != "palantir-composition") { error = "not a Palantir composition"; return false; }
    if (j.value("version", 0) > kCompositionVersion)
      warnings.push_back("file was written by a newer Palantir (version " + std::to_string(j.value("version", 0)) + ")");

    Composition c;
    c.name = j.value("name", path.stem().string());
    c.width = std::clamp(j.value("width", 1920), 16, 8192);
    c.height = std::clamp(j.value("height", 1080), 16, 8192);
    c.quantize = static_cast<Quantize>(std::clamp(j.value("quantize", 0), 0, static_cast<int>(Quantize::Count) - 1));
    c.master = makeFloatParam(c.newId(), "master", "Master", 1.f, 0.f, 1.f);
    if (j.contains("master")) applyParam(j["master"], c.master);
    c.crossfader = makeFloatParam(c.newId(), "crossfader", "Crossfader", 0.5f, 0.f, 1.f);
    if (j.contains("crossfader")) applyParam(j["crossfader"], c.crossfader);
    c.crossfadeCurve = static_cast<CrossfadeCurve>(std::clamp(j.value("crossfadeCurve", 1), 0, static_cast<int>(CrossfadeCurve::Count) - 1));
    std::map<uint64_t, uint64_t> groupIds;  // saved id -> new id (slices refer to groups by id)
    for (auto& jg : j.value("groups", json::array())) {
      LayerGroup g = makeGroup(c, jg.value("name", "Group"));
      if (jg.contains("id")) groupIds[jg["id"].get<uint64_t>()] = g.id;
      if (jg.contains("opacity")) applyParam(jg["opacity"], g.opacity);
      g.bypassed = jg.value("bypassed", false);
      c.groups.push_back(std::move(g));
    }
    effectsFromJson(j.value("effects", json::array()), c.effects, c, base, warnings);
    for (auto& jc : j.value("columns", json::array()))
      c.columns.push_back({c.newId(), jc.value("name", "Column " + std::to_string(c.columns.size() + 1))});

    for (auto& jl : j.value("layers", json::array())) {
      Layer l = makeLayer(c, jl.value("name", "Layer"), c.columns.size());
      if (jl.contains("opacity")) applyParam(jl["opacity"], l.opacity);
      if (jl.contains("volume")) applyParam(jl["volume"], l.volume);
      l.blend = static_cast<BlendMode>(std::clamp(jl.value("blend", 0), 0, static_cast<int>(BlendMode::Count) - 1));
      if (jl.contains("blendPlugin") && jl["blendPlugin"].is_object()) {
        l.blendPlugin = pathFromJson(jl["blendPlugin"], base);
        std::string err;
        if (!sourceParams(l.blendPlugin, c, l.blendParams, false, err)) warnings.push_back("layer '" + l.name + "' blend plugin: " + err);
        applyParamsByName(jl.value("blendParams", json::array()), l.blendParams, warnings, "layer '" + l.name + "' blend");
      }
      l.bypassed = jl.value("bypassed", false);
      l.solo = jl.value("solo", false);
      l.crossfade = static_cast<CrossfadeSide>(std::clamp(jl.value("crossfade", 0), 0, static_cast<int>(CrossfadeSide::Count) - 1));
      if (const int gi = jl.value("group", -1); gi >= 0 && gi < static_cast<int>(c.groups.size())) l.group = c.groups[static_cast<size_t>(gi)].id;
      l.transitionSeconds = jl.value("transition", 0.f);
      l.transitionStyle = static_cast<TransitionStyle>(std::clamp(jl.value("transitionStyle", 0), 0, static_cast<int>(TransitionStyle::Count) - 1));
      if (jl.contains("transitionPlugin") && jl["transitionPlugin"].is_object()) l.transitionPlugin = pathFromJson(jl["transitionPlugin"], base);
      if (jl.contains("autopilot")) {
        const auto& ja = jl["autopilot"];
        l.autopilot.mode = static_cast<AutopilotMode>(std::clamp(ja.value("mode", 0), 0, static_cast<int>(AutopilotMode::Count) - 1));
        l.autopilot.inBeats = ja.value("inBeats", true);
        l.autopilot.amount = ja.value("amount", 8.f);
      }
      effectsFromJson(jl.value("effects", json::array()), l.effects, c, base, warnings);
      const auto clips = jl.value("clips", json::array());
      for (size_t m = 0; m < clips.size() && m < l.clips.size(); ++m)
        if (!clips[m].is_null()) l.clips[m] = clipFromJson(clips[m], c, base, warnings);
      c.layers.push_back(std::move(l));
    }
    for (auto& jc : j.value("timecodeCues", json::array())) {
      TimecodeCue cue;
      cue.id = c.newId();
      if (auto tc = parseTimecode(jc.value("at", ""))) cue.at = *tc;
      else { warnings.push_back("bad timecode cue '" + jc.value("at", "") + "'"); continue; }
      cue.column = jc.value("column", 0);
      cue.name = jc.value("name", "");
      c.timecodeCues.push_back(cue);
    }
    // Decks (older files have none: a single deck).
    c.decks.clear();
    const auto decks = j.value("decks", json::array());
    c.activeDeck = std::clamp(j.value("activeDeck", 0), 0, std::max(0, static_cast<int>(decks.size()) - 1));
    for (size_t d = 0; d < decks.size(); ++d) {
      const json& jd = decks[d];
      Deck dk{c.newId(), jd.value("name", "Deck " + std::to_string(d + 1)), {}, {}};
      if (static_cast<int>(d) != c.activeDeck) {
        for (auto& name : jd.value("columns", json::array())) dk.columns.push_back({c.newId(), name.get<std::string>()});
        const auto layers = jd.value("layers", json::array());
        for (size_t li = 0; li < layers.size() && li < c.layers.size(); ++li) {
          std::vector<std::optional<Clip>> slots(dk.columns.size());
          for (size_t m = 0; m < layers[li].size() && m < slots.size(); ++m)
            if (!layers[li][m].is_null()) slots[m] = clipFromJson(layers[li][m], c, base, warnings);
          dk.clips[c.layers[li].id] = std::move(slots);
        }
      }
      c.decks.push_back(std::move(dk));
    }
    if (c.decks.empty()) { c.decks.push_back({c.newId(), "Deck 1", {}, {}}); c.activeDeck = 0; }
    if (j.contains("output")) {
      c.output = outputFromJson(j["output"]);
      for (auto& sc : c.output.screens) { sc.id = c.newId(); for (auto& sl : sc.slices) sl.id = c.newId(); }
      for (auto& f : c.output.fixtures) f.id = c.newId();
      for (auto& sc : c.output.screens)
        for (auto& sl : sc.slices) {
          auto it = groupIds.find(sl.sourceGroup);
          sl.sourceGroup = it == groupIds.end() ? 0 : it->second;
        }
    }
    out.comp = std::move(c);
    out.bpm = std::clamp(j.value("bpm", 120.0), 20.0, 400.0);
    return true;
  } catch (const std::exception& e) {
    error = std::string("composition file: ") + e.what();
    return false;
  }
}

}  // namespace palantir::core
