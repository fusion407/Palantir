#include "api/rest_api.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/expr.h"
#include "core/media_relink.h"
#include "core/paths.h"
#include "core/serialize.h"
#include "media/video_file.h"

namespace palantir::api {
namespace {

using nlohmann::json;
using namespace palantir::core;
namespace fs = std::filesystem;

constexpr const char* kPrefix = "/api/v1/";

// ---- enum names -------------------------------------------------------------------

constexpr const char* kKinds[] = {"manual", "timeline", "bpm", "audio"};
constexpr const char* kShapes[] = {"ramp-up", "ramp-down", "triangle", "sine", "square", "pulse"};
constexpr const char* kBands[] = {"bass", "low-mid", "mid", "high", "level"};
constexpr const char* kBlends[] = {"normal", "add", "screen", "multiply", "overlay", "difference", "lighten", "darken", "subtract"};
constexpr const char* kQuantize[] = {"off", "beat", "bar"};
constexpr const char* kTransitionStyles[] = {"crossfade", "additive", "dip", "wipe"};
static_assert(std::size(kTransitionStyles) == static_cast<size_t>(TransitionStyle::Count), "a name per style");
constexpr const char* kPlayModes[] = {"loop", "bounce", "once-hold", "random-beat", "once-clear"};
static_assert(std::size(kPlayModes) == static_cast<size_t>(PlayMode::Count), "a name per play mode");
constexpr const char* kAutopilot[] = {"off", "next", "random"};

template <size_t N>
int indexOf(const char* const (&names)[N], const std::string& s) {
  std::string l = s;
  std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (size_t i = 0; i < N; ++i) if (l == names[i]) return static_cast<int>(i);
  return -1;
}

const char* typeName(ParamType t) {
  switch (t) {
    case ParamType::Float: return "float";
    case ParamType::Int: return "int";
    case ParamType::Bool: return "bool";
    case ParamType::Color: return "color";
    case ParamType::Point2D: return "point2d";
  }
  return "float";
}

const char* sourceKindName(SourceKind k) {
  switch (k) {
    case SourceKind::Generator: return "generator";
    case SourceKind::Movie: return "movie";
    case SourceKind::Spout: return "spout";
    case SourceKind::Ndi: return "ndi";
    case SourceKind::Camera: return "camera";
  }
  return "generator";
}

std::string utf8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}
fs::path fromUtf8(const std::string& s) { return fs::path(reinterpret_cast<const char8_t*>(s.c_str())); }

// ---- state ------------------------------------------------------------------------

struct PathIndex {
  std::map<uint64_t, std::string> byId;
  explicit PathIndex(const Composition& c) { for (auto& r : listParams(c)) byId[r.param->id] = r.path; }
};

json phaseJson(const PhaseSource& p) {
  return {{"kind", kKinds[static_cast<int>(p.kind)]}, {"shape", kShapes[static_cast<int>(p.shape)]},
          {"seconds", p.seconds},                    {"beats", p.beats},
          {"band", kBands[static_cast<int>(p.band)]}, {"gain", p.gain},
          {"threshold", p.threshold},                 {"from", p.from},
          {"to", p.to},                               {"fromValue", p.fromV},
          {"restartWithClip", p.clipTime},
          {"blend", p.hueBlend ? "hue" : "rgb"},
          {"toValue", p.toV}};
}

json paramJson(const Param& p, const PathIndex& idx) {
  json v;
  if (p.type == ParamType::Color) v = {p.value[0], p.value[1], p.value[2], p.value[3]};
  else if (p.type == ParamType::Point2D) v = {p.value[0], p.value[1]};
  else if (p.type == ParamType::Bool) v = p.value[0] >= 0.5f;
  else v = p.value[0];
  auto it = idx.byId.find(p.id);
  return {{"path", it == idx.byId.end() ? "" : it->second},
          {"name", p.name},
          {"label", p.label},
          {"type", typeName(p.type)},
          {"value", v},
          {"min", p.min},
          {"max", p.max},
          {"phase", phaseJson(p.phase)},
          {"modifiers", modifiersToJson(p.modifiers)}};
}

json effectsJson(const std::vector<Effect>& fx, const PathIndex& idx) {
  json arr = json::array();
  for (auto& e : fx) {
    json params = json::array();
    for (auto& p : e.params) params.push_back(paramJson(p, idx));
    arr.push_back({{"id", e.id}, {"name", e.name}, {"path", utf8(e.path)}, {"plugin", e.path.extension() == ".dll" ? "ffgl" : "isf"},
                   {"bypassed", e.bypassed}, {"mix", paramJson(e.mix, idx)}, {"params", params}});
  }
  return arr;
}

json stateObject(const Engine& engine, const std::string& file) {
  const Composition& c = engine.composition();
  const PathIndex idx(c);
  json j;
  j["name"] = c.name;
  j["file"] = file;
  j["width"] = c.width;
  j["height"] = c.height;
  j["tempo"] = {{"bpm", engine.clock().bpm()}, {"beat", engine.beats()}};
  j["quantize"] = kQuantize[static_cast<int>(c.quantize)];
  j["master"] = paramJson(c.master, idx);
  j["crossfader"] = paramJson(c.crossfader, idx);
  j["crossfadeCurve"] = c.crossfadeCurve == CrossfadeCurve::Linear ? "linear" : "power";
  j["groups"] = json::array();
  for (size_t g = 0; g < c.groups.size(); ++g)
    j["groups"].push_back({{"index", g + 1}, {"id", c.groups[g].id}, {"name", c.groups[g].name},
                           {"opacity", paramJson(c.groups[g].opacity, idx)}, {"bypassed", c.groups[g].bypassed}});
  j["effects"] = effectsJson(c.effects, idx);
  j["canUndo"] = engine.canUndo();
  j["canRedo"] = engine.canRedo();
  j["lastColumn"] = engine.lastColumn() >= 0 ? json(engine.lastColumn() + 1) : json(nullptr);
  j["columns"] = json::array();
  for (size_t i = 0; i < c.columns.size(); ++i) j["columns"].push_back({{"index", i + 1}, {"name", c.columns[i].name}});
  j["activeDeck"] = c.activeDeck + 1;
  j["decks"] = json::array();
  for (size_t d = 0; d < c.decks.size(); ++d) j["decks"].push_back({{"index", d + 1}, {"name", c.decks[d].name}, {"active", static_cast<int>(d) == c.activeDeck}});
  j["layers"] = json::array();
  for (size_t n = 0; n < c.layers.size(); ++n) {
    const Layer& l = c.layers[n];
    json jl = {{"index", n + 1},
               {"name", l.name},
               {"opacity", paramJson(l.opacity, idx)},
               {"volume", paramJson(l.volume, idx)},
               {"blend", kBlends[static_cast<int>(l.blend)]},
               {"bypassed", l.bypassed},
               {"solo", l.solo},
               {"crossfade", l.crossfade == CrossfadeSide::A ? "a" : l.crossfade == CrossfadeSide::B ? "b" : "none"},
               {"group", [&]() -> json { for (size_t g = 0; g < c.groups.size(); ++g) if (c.groups[g].id == l.group) return g + 1; return nullptr; }()},
               {"transition", l.transitionSeconds},
               {"transitionStyle", kTransitionStyles[static_cast<int>(l.transitionStyle)]},
               {"transitionPlugin", l.transitionPlugin.empty() ? json(nullptr) : json(utf8(l.transitionPlugin))},
               {"blendPlugin", l.blendPlugin.empty() ? json(nullptr) : json(utf8(l.blendPlugin))},
               {"autopilot", {{"mode", kAutopilot[static_cast<int>(l.autopilot.mode)]}, {"amount", l.autopilot.amount},
                              {"unit", l.autopilot.inBeats ? "beats" : "seconds"}}},
               {"activeColumn", l.activeColumn >= 0 ? json(l.activeColumn + 1) : json(nullptr)},
               {"holding", l.activeColumn == kHeld && l.held ? json(l.held->name) : json(nullptr)},
               {"effects", effectsJson(l.effects, idx)}};
    jl["clips"] = json::array();
    for (size_t m = 0; m < l.clips.size(); ++m) {
      if (!l.clips[m]) { jl["clips"].push_back(nullptr); continue; }
      const Clip& cl = *l.clips[m];
      json params = json::array();
      for (auto& p : cl.params) params.push_back(paramJson(p, idx));
      json cues = json::array();
      for (int q = 0; q < kCueSlots; ++q) cues.push_back(cl.cues[q] >= 0 ? json(cl.cues[q]) : json(nullptr));
      jl["clips"].push_back({{"index", m + 1},
                             {"id", cl.id},
                             {"name", cl.name},
                             {"kind", sourceKindName(cl.source.kind)},
                             {"source", utf8(cl.source.path)},
                             {"active", l.activeColumn == static_cast<int>(m)},
                             {"playMode", kPlayModes[static_cast<int>(cl.playMode)]},
                             {"reverse", cl.reverse},
                             {"chaseTimecode", cl.chaseTimecode},
                             {"chaseStart", formatTimecode(cl.chaseStart)},
                             {"transition", cl.ownTransition ? json{{"seconds", cl.transitionSeconds}, {"style", kTransitionStyles[static_cast<int>(cl.transitionStyle)]},
                                                                {"plugin", cl.transitionPlugin.empty() ? json(nullptr) : json(utf8(cl.transitionPlugin))}} : json(nullptr)},
                             {"cues", cues},
                             {"speed", paramJson(cl.speed, idx)},
                             {"volume", cl.volume.id ? paramJson(cl.volume, idx) : json(nullptr)},
                             {"params", params},
                             {"effects", effectsJson(cl.effects, idx)}});
    }
    j["layers"].push_back(jl);
  }
  return j;
}

// ---- helpers -------------------------------------------------------------------------

std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> parts;
  std::stringstream ss(s);
  std::string part;
  while (std::getline(ss, part, '/')) if (!part.empty()) parts.push_back(part);
  return parts;
}

int toIndex(const std::string& s) {
  if (s.empty() || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) return -1;
  const long v = std::strtol(s.c_str(), nullptr, 10);
  return v > 0 ? static_cast<int>(v - 1) : -1;
}

HttpResponse ok(const json& j = {{"ok", true}}) { return HttpResponse::json(200, j.dump()); }
HttpResponse bad(const std::string& m) { return HttpResponse::error(400, m); }
HttpResponse notFound(const std::string& m = "not found") { return HttpResponse::error(404, m); }

json parseBody(const HttpRequest& r) {
  if (r.body.empty()) return json::object();
  return json::parse(r.body);  // throws -> 500 with message; caller wraps as 400
}

bool parseTarget(const std::string& t, Target& out) {
  const auto p = split(t);
  if (t == "composition") { out = Target::composition(); return true; }
  if (p.size() == 2 && p[0] == "layers" && toIndex(p[1]) >= 0) { out = Target::ofLayer(toIndex(p[1])); return true; }
  if (p.size() == 4 && p[0] == "layers" && p[2] == "clips" && toIndex(p[1]) >= 0 && toIndex(p[3]) >= 0) {
    out = Target::ofClip(toIndex(p[1]), toIndex(p[3]));
    return true;
  }
  return false;
}

std::string mimeFor(const fs::path& p) {
  const auto e = p.extension().string();
  if (e == ".html") return "text/html; charset=utf-8";
  if (e == ".js") return "text/javascript";
  if (e == ".css") return "text/css";
  if (e == ".json") return "application/json";
  if (e == ".png") return "image/png";
  if (e == ".svg") return "image/svg+xml";
  return "application/octet-stream";
}

HttpResponse serveStatic(const HttpRequest& req, const ApiContext& ctx) {
  if (ctx.webRoot.empty()) return notFound();
  std::string rel = req.path == "/" ? "index.html" : req.path.substr(1);
  if (rel.find("..") != std::string::npos) return notFound();
  const fs::path file = ctx.webRoot / fromUtf8(rel);
  std::ifstream f(file, std::ios::binary);
  if (!f) return notFound();
  std::stringstream ss;
  ss << f.rdbuf();
  return {200, mimeFor(file), ss.str(), {}};
}

// ---- params ----------------------------------------------------------------------------

HttpResponse paramRoute(const HttpRequest& req, ApiContext& ctx, std::string path) {
  bool phase = false;
  if (path.size() > 6 && path.compare(path.size() - 6, 6, "/phase") == 0) { phase = true; path.resize(path.size() - 6); }
  bool mods = false;
  if (path.size() > 10 && path.compare(path.size() - 10, 10, "/modifiers") == 0) { mods = true; path.resize(path.size() - 10); }
  const Composition& c = ctx.engine->composition();
  const Param* p = resolveParam(c, path);
  if (!p) return notFound("no parameter at '" + path + "'");
  if (mods) {
    if (req.method == "GET") return ok(modifiersToJson(p->modifiers));
    if (req.method != "PUT") return HttpResponse::error(405, "use GET or PUT");
    if (!p->animatable()) return bad("this parameter type takes no modifiers");
    const json b = parseBody(req);
    if (!b.is_array()) return bad("body: a list like [{\"kind\":\"Smooth\",\"a\":0.2}]");
    for (auto& m : b) {
      const std::string kind = m.value("kind", "");
      bool known = false;
      for (int i = 0; i < static_cast<int>(ModifierKind::Count); ++i) known |= kind == modifierName(static_cast<ModifierKind>(i));
      if (!known) return bad("kind: Smooth|Envelope|LFO|Curve|Steps|Invert|Jitter|Expression");
      if (kind == "Expression") {
        std::string err;
        if (!Expr::compile(m.value("expr", std::string("x")), err)) return bad("expr: " + err);
      }
    }
    if (b.size() > kMaxModifiers) return bad("at most 8 modifiers");
    const auto list = modifiersFromJson(b);
    if (list != p->modifiers) ctx.apply(cmd::SetModifiers{p->id, list});
    return ok(modifiersToJson(list));
  }
  const PathIndex idx(c);
  if (req.method == "GET") {
    if (phase) return ok(phaseJson(p->phase));
    json j = paramJson(*p, idx);
    if (ctx.modContext && p->animatable()) {  // after source and modifiers
      float live[4];
      evaluate(*p, ctx.modContext(), live);
      if (p->type == ParamType::Color) j["live"] = {live[0], live[1], live[2], live[3]};
      else if (p->type == ParamType::Point2D) j["live"] = {live[0], live[1]};
      else j["live"] = live[0];
    }
    return ok(j);
  }
  if (req.method != "PUT") return HttpResponse::error(405, "use GET or PUT");
  const json b = parseBody(req);
  if (phase) {
    PhaseSource ph = p->phase;
    if (b.contains("kind")) { const int k = indexOf(kKinds, b["kind"].get<std::string>()); if (k < 0) return bad("kind: manual|timeline|bpm|audio"); ph.kind = static_cast<PhaseKind>(k); }
    if (b.contains("shape")) { const int s = indexOf(kShapes, b["shape"].get<std::string>()); if (s < 0) return bad("unknown shape"); ph.shape = static_cast<Shape>(s); }
    if (b.contains("band")) { const int s = indexOf(kBands, b["band"].get<std::string>()); if (s < 0) return bad("unknown band"); ph.band = static_cast<AudioBand>(s); }
    ph.seconds = b.value("seconds", ph.seconds);
    ph.beats = b.value("beats", ph.beats);
    ph.gain = b.value("gain", ph.gain);
    ph.threshold = b.value("threshold", ph.threshold);
    ph.from = b.value("from", ph.from);
    ph.to = b.value("to", ph.to);
    ph.clipTime = b.value("restartWithClip", ph.clipTime);
    if (b.contains("blend")) {  // colours: "rgb" (straight) or "hue" (round the colour wheel)
      const std::string bl = b["blend"].get<std::string>();
      if (bl != "rgb" && bl != "hue") return bad("blend: rgb|hue");
      ph.hueBlend = bl == "hue";
    }
    // Colour / 2D params blend between two values: [r,g,b,a] or [x,y].
    for (auto [key, dst] : {std::pair{"fromValue", &ph.fromV}, std::pair{"toValue", &ph.toV}}) {
      if (!b.contains(key)) continue;
      if (!b[key].is_array()) return bad(std::string(key) + ": a list like [1,0,0,1]");
      for (size_t i = 0; i < 4 && i < b[key].size(); ++i) (*dst)[i] = b[key][i].get<float>();
    }
    if (!ctx.apply(cmd::SetPhase{p->id, ph})) return bad("rejected");
  } else {
    float v[4] = {p->value[0], p->value[1], p->value[2], p->value[3]};
    if (b.contains("normalized")) {
      v[0] = p->min + std::clamp(b["normalized"].get<float>(), 0.f, 1.f) * (p->max - p->min);
    } else if (b.contains("value")) {
      const json& jv = b["value"];
      if (jv.is_boolean()) v[0] = jv.get<bool>() ? 1.f : 0.f;
      else if (jv.is_number()) v[0] = jv.get<float>();
      else if (jv.is_array()) for (size_t i = 0; i < 4 && i < jv.size(); ++i) v[i] = jv[i].get<float>();
      else return bad("value must be a number, bool or array");
    } else {
      return bad("body needs \"value\" or \"normalized\"");
    }
    if (!ctx.apply(cmd::SetParam{p->id, {v[0], v[1], v[2], v[3]}})) return bad("rejected");
  }
  const Param* after = resolveParam(ctx.engine->composition(), path);
  return ok(after ? paramJson(*after, PathIndex(ctx.engine->composition())) : json{{"ok", true}});
}

}  // namespace

std::string stateJson(const Engine& engine, const std::string& currentFile) {
  return stateObject(engine, currentFile).dump();
}

HttpResponse handleRequest(const HttpRequest& req, ApiContext& ctx) {
  if (req.path.rfind(kPrefix, 0) != 0) return req.method == "GET" ? serveStatic(req, ctx) : notFound();
  const std::string rest = req.path.substr(std::char_traits<char>::length(kPrefix));
  const auto p = split(rest);
  const std::string& m = req.method;
  const auto& comp = ctx.engine->composition();
  try {
    if (p.empty()) return ok({{"name", "Palantir"}, {"api", "v1"}, {"openapi", "/api/v1/openapi.json"}});
    if (rest == "openapi.json") return HttpResponse::json(200, openApiJson());

    // --- composition ---
    if (p[0] == "composition" && p.size() == 1) {
      if (m == "GET") return HttpResponse::json(200, stateJson(*ctx.engine, ctx.currentFile ? ctx.currentFile() : ""));
      if (m == "PUT") {
        const json b = parseBody(req);
        if (b.contains("crossfadeCurve")) ctx.apply(cmd::SetCrossfadeCurve{b["crossfadeCurve"].get<std::string>() == "linear" ? CrossfadeCurve::Linear : CrossfadeCurve::ConstantPower});
        if (b.contains("quantize")) {
          const int q = indexOf(kQuantize, b["quantize"].get<std::string>());
          if (q < 0) return bad("quantize: off|beat|bar");
          ctx.apply(cmd::SetQuantize{static_cast<Quantize>(q)});
        }
        return ok();
      }
    }
    if (p[0] == "composition" && p.size() == 2 && m == "POST" && (p[1] == "open" || p[1] == "save")) {
      const json b = parseBody(req);
      const std::string path = b.value("path", "");
      if (path.empty() && p[1] == "open") return bad("body needs \"path\"");
      std::string err;
      auto& fn = p[1] == "open" ? ctx.openComposition : ctx.saveComposition;
      if (!fn || !fn(path, err)) return bad(err.empty() ? "failed" : err);
      return ok({{"ok", true}, {"file", ctx.currentFile ? ctx.currentFile() : ""}});
    }
    if (rest == "undo" && m == "POST") return ok({{"ok", ctx.undo && ctx.undo()}});
    if (rest == "redo" && m == "POST") return ok({{"ok", ctx.redo && ctx.redo()}});
    if (rest == "clear" && m == "POST") { ctx.apply(cmd::ClearAll{}); return ok(); }
    if (rest == "next" && m == "POST") return ok({{"ok", ctx.apply(cmd::NextColumn{})}});
    if (rest == "prev" && m == "POST") return ok({{"ok", ctx.apply(cmd::PrevColumn{})}});

    // --- tempo ---
    if (p[0] == "tempo") {
      auto linkJson = [&]() {
        const int peers = ctx.linkPeers ? ctx.linkPeers() : -1;
        return json{{"enabled", peers >= 0}, {"peers", std::max(peers, 0)}};
      };
      if (p.size() == 1 && m == "GET") return ok({{"bpm", ctx.engine->clock().bpm()}, {"beat", ctx.engine->beats()}, {"link", linkJson()}});
      if (p.size() == 1 && m == "PUT") {
        const json b = parseBody(req);
        if (!b.contains("bpm") && !b.contains("link")) return bad("body needs \"bpm\" or \"link\"");
        if (b.contains("link")) {
          if (!ctx.setLink) return bad("Ableton Link is not available");
          ctx.setLink(b["link"].get<bool>());
        }
        if (b.contains("bpm")) ctx.apply(cmd::SetBpm{b["bpm"].get<double>()});
        return ok({{"bpm", ctx.engine->clock().bpm()}});
      }
      if (p.size() == 2 && m == "POST" && p[1] == "tap") { ctx.apply(cmd::TapTempo{}); return ok({{"bpm", ctx.engine->clock().bpm()}}); }
      if (p.size() == 2 && m == "POST" && p[1] == "resync") { ctx.apply(cmd::Resync{}); return ok(); }
    }

    // --- params ---
    if (p[0] == "params") {
      if (p.size() == 1 && m == "GET") {
        const PathIndex idx(comp);
        json arr = json::array();
        for (auto& r : listParams(comp)) arr.push_back(paramJson(*r.param, idx));
        return ok(arr);
      }
      return paramRoute(req, ctx, rest.substr(7));  // after "params/"
    }

    // --- columns ---
    if (p[0] == "columns") {
      if (p.size() == 1 && m == "POST") { ctx.apply(cmd::AddColumn{}); return HttpResponse::json(201, json{{"columns", ctx.engine->composition().columns.size()}}.dump()); }
      if (p.size() == 3 && p[2] == "trigger" && m == "POST") {
        const int c = toIndex(p[1]);
        return ctx.apply(cmd::TriggerColumn{c}) ? ok() : notFound("no such column");
      }
    }

    // --- layers & clips ---
    if (p[0] == "layers") {
      if (p.size() == 1 && m == "POST") { ctx.apply(cmd::AddLayer{}); return HttpResponse::json(201, json{{"layers", ctx.engine->composition().layers.size()}}.dump()); }
      const int l = p.size() >= 2 ? toIndex(p[1]) : -1;
      if (l < 0 || l >= static_cast<int>(comp.layers.size())) return notFound("no such layer");
      if (p.size() == 2 && m == "PUT") {
        const json b = parseBody(req);
        if (b.contains("blend")) {
          const int bl = indexOf(kBlends, b["blend"].get<std::string>());
          if (bl < 0) return bad("unknown blend mode");
          ctx.apply(cmd::SetLayerBlend{l, static_cast<BlendMode>(bl)});
        }
        if (b.contains("bypassed")) ctx.apply(cmd::SetLayerBypass{l, b["bypassed"].get<bool>()});
        if (b.contains("solo")) ctx.apply(cmd::SetLayerSolo{l, b["solo"].get<bool>()});
        if (b.contains("crossfade")) {
          const std::string side = b["crossfade"].get<std::string>();
          ctx.apply(cmd::SetLayerCrossfade{l, side == "a" || side == "A" ? CrossfadeSide::A : side == "b" || side == "B" ? CrossfadeSide::B : CrossfadeSide::None});
        }
        if (b.contains("group")) {
          const json& g = b["group"];
          uint64_t gid = 0;
          if (g.is_number_integer()) {
            const int gi = g.get<int>() - 1;
            if (gi < 0 || gi >= static_cast<int>(comp.groups.size())) return bad("no such group");
            gid = comp.groups[static_cast<size_t>(gi)].id;
          }
          ctx.apply(cmd::SetLayerGroup{l, gid});
        }
        if (b.contains("transition")) ctx.apply(cmd::SetLayerTransition{l, b["transition"].get<float>()});
        if (b.contains("blendPlugin")) {  // an FFGL mixer .dll as the blend mode; null = the built-in mode
          const std::filesystem::path plug = b["blendPlugin"].is_null() ? std::filesystem::path() : fromUtf8(b["blendPlugin"].get<std::string>());
          if (plug != comp.layers[static_cast<size_t>(l)].blendPlugin && !ctx.apply(cmd::SetLayerBlendPlugin{l, plug}))
            return bad("blendPlugin: not an FFGL mixer plugin (or it could not be loaded)");
        }
        if (b.contains("transitionPlugin")) {  // an FFGL mixer .dll as the transition; null = transitionStyle
          const std::filesystem::path plug = b["transitionPlugin"].is_null() ? std::filesystem::path() : fromUtf8(b["transitionPlugin"].get<std::string>());
          if (plug != comp.layers[static_cast<size_t>(l)].transitionPlugin && !ctx.apply(cmd::SetLayerTransitionPlugin{l, plug}))
            return bad("transitionPlugin: not an FFGL mixer plugin (or it could not be loaded)");
        }
        if (b.contains("transitionStyle")) {
          const int st = indexOf(kTransitionStyles, b["transitionStyle"].get<std::string>());
          if (st < 0) return bad("transitionStyle: crossfade|additive|dip|wipe");
          ctx.apply(cmd::SetLayerTransitionStyle{l, static_cast<TransitionStyle>(st)});
        }
        if (b.contains("autopilot")) {
          const json& a = b["autopilot"];
          Autopilot ap = comp.layers[static_cast<size_t>(l)].autopilot;
          if (a.contains("mode")) { const int am = indexOf(kAutopilot, a["mode"].get<std::string>()); if (am < 0) return bad("autopilot mode: off|next|random"); ap.mode = static_cast<AutopilotMode>(am); }
          ap.amount = a.value("amount", ap.amount);
          if (a.contains("unit")) ap.inBeats = a["unit"].get<std::string>() != "seconds";
          ctx.apply(cmd::SetAutopilot{l, ap});
        }
        return ok();
      }
      if (p.size() == 3 && p[2] == "clear" && m == "POST") { ctx.apply(cmd::ClearLayer{l}); return ok(); }
      if (p.size() >= 4 && p[2] == "clips") {
        const int c = toIndex(p[3]);
        if (c < 0 || c >= static_cast<int>(comp.columns.size())) return notFound("no such column");
        if (p.size() == 4 && m == "PUT") {
          const json b = parseBody(req);
          const std::string kind = b.value("kind", "");
          const std::string path = b.value("path", b.value("sender", ""));
          if (path.empty()) return bad("body needs \"path\" (or \"sender\" for spout / ndi / camera)");
          SourceKind k = SourceKind::Generator;
          if (kind == "movie" || (kind.empty() && media::isVideoFileExtension(fromUtf8(path)))) k = SourceKind::Movie;
          else if (kind == "spout") k = SourceKind::Spout;
          else if (kind == "ndi") k = SourceKind::Ndi;
          else if (kind == "camera") k = SourceKind::Camera;
          if (!ctx.apply(cmd::AssignClip{l, c, {k, fromUtf8(path)}, b.value("name", "")})) return bad("rejected");
          return HttpResponse::json(201, json{{"ok", true}}.dump());
        }
        if (p.size() == 4 && m == "DELETE") return ctx.apply(cmd::RemoveClip{l, c}) ? ok() : notFound("cell is empty");
        if (p.size() == 5 && p[4] == "trigger" && m == "POST") return ctx.apply(cmd::TriggerClip{l, c}) ? ok() : notFound("cell is empty");
        if (p.size() == 5 && p[4] == "thumbnail.png" && m == "GET") {
          const std::string png = ctx.thumbnailPng ? ctx.thumbnailPng(l, c) : "";
          if (png.empty()) return notFound("no thumbnail (yet)");
          return {200, "image/png", png, {}};
        }
        if (p.size() == 5 && p[4] == "transport" && m == "PUT") {
          if (!comp.clipAt(l, c)) return notFound("cell is empty");
          const json b = parseBody(req);
          if (b.contains("playMode")) {
            const int pm = indexOf(kPlayModes, b["playMode"].get<std::string>());
            if (pm < 0) return bad("playMode: loop|bounce|once-hold|random-beat|once-clear");
            ctx.apply(cmd::SetClipPlayMode{l, c, static_cast<PlayMode>(pm)});
          }
          if (b.contains("reverse")) ctx.apply(cmd::SetClipReverse{l, c, b["reverse"].get<bool>()});
          if (b.contains("transition")) {  // null: use the layer's; {"seconds":0.5,"style":"wipe"}: the clip's own
            const Clip& cl = *comp.clipAt(l, c);
            if (b["transition"].is_null()) {
              ctx.apply(cmd::SetClipTransition{l, c, false, cl.transitionSeconds, cl.transitionStyle, cl.transitionPlugin});
            } else {
              const json& t = b["transition"];
              TransitionStyle style = cl.transitionStyle;
              if (t.contains("style")) {
                const int st = indexOf(kTransitionStyles, t["style"].get<std::string>());
                if (st < 0) return bad("transition.style: crossfade|additive|dip|wipe");
                style = static_cast<TransitionStyle>(st);
              }
              std::filesystem::path plug = cl.transitionPlugin;
              if (t.contains("plugin")) plug = t["plugin"].is_null() ? std::filesystem::path() : fromUtf8(t["plugin"].get<std::string>());
              if (!ctx.apply(cmd::SetClipTransition{l, c, true, t.value("seconds", cl.transitionSeconds), style, plug}) &&
                  plug != cl.transitionPlugin)
                return bad("transition.plugin: not an FFGL mixer plugin (or it could not be loaded)");
            }
          }
          if (b.contains("chaseTimecode") || b.contains("chaseStart")) {
            const Clip& cl = *comp.clipAt(l, c);
            Timecode start = cl.chaseStart;
            if (b.contains("chaseStart")) {
              const auto tc = parseTimecode(b["chaseStart"].get<std::string>());
              if (!tc) return bad("chaseStart: HH:MM:SS:FF");
              start = *tc;
            }
            ctx.apply(cmd::SetClipChase{l, c, b.value("chaseTimecode", cl.chaseTimecode), start});
          }
          return ok();
        }
        if (p.size() == 6 && p[4] == "cues") {
          const int q = toIndex(p[5]);
          if (q < 0 || q >= kCueSlots) return notFound("cue 1-4");
          if (m == "PUT") return ctx.apply(cmd::SetCue{l, c, q, parseBody(req).value("seconds", -1.0)}) ? ok() : notFound("cell is empty");
          if (m == "POST") return ctx.apply(cmd::JumpToCue{l, c, q}) ? ok() : bad("cue not set");
        }
      }
    }

    // --- effects ---
    if (p[0] == "effects") {
      if (p.size() == 1 && m == "POST") {
        const json b = parseBody(req);
        Target t;
        if (!parseTarget(b.value("target", "composition"), t)) return bad("target: composition | layers/N | layers/N/clips/M");
        const std::string path = b.value("path", "");
        if (!ctx.apply(cmd::AddEffect{t, fromUtf8(path)})) return bad("not an ISF/FFGL effect, or bad target");
        const auto* chain = ctx.engine->effectsOf(t);
        return HttpResponse::json(201, json{{"id", chain && !chain->empty() ? chain->back().id : 0}}.dump());
      }
      if (p.size() >= 2) {
        const uint64_t id = std::strtoull(p[1].c_str(), nullptr, 10);
        if (!ctx.engine->findEffect(id)) return notFound("no such effect");
        if (p.size() == 2 && m == "DELETE") { ctx.apply(cmd::RemoveEffect{id}); return ok(); }
        if (p.size() == 2 && m == "PUT") {
          const json b = parseBody(req);
          if (b.contains("bypassed")) ctx.apply(cmd::SetEffectBypass{id, b["bypassed"].get<bool>()});
          return ok();
        }
        if (p.size() == 3 && p[2] == "move" && m == "POST")
          return ok({{"ok", ctx.apply(cmd::MoveEffect{id, parseBody(req).value("delta", 0)})}});
      }
    }

    // --- timecode ---
    if (p[0] == "timecode") {
      auto cuesJson = [&]() {
        json arr = json::array();
        for (auto& cue : ctx.engine->composition().timecodeCues)
          arr.push_back({{"at", formatTimecode(cue.at)}, {"column", cue.column + 1}, {"name", cue.name}});
        return arr;
      };
      if (p.size() == 1 && m == "GET") {
        const std::string now = ctx.timecodeNow ? ctx.timecodeNow() : "";
        return ok({{"locked", !now.empty()}, {"timecode", now.empty() ? json(nullptr) : json(now)},
                   {"fps", ctx.timecodeFps ? ctx.timecodeFps() : 0}, {"cues", cuesJson()}});
      }
      if (p.size() == 2 && p[1] == "cues" && m == "GET") return ok(cuesJson());
      if (p.size() == 2 && p[1] == "cues" && m == "PUT") {
        const json b = parseBody(req);
        if (!b.is_array()) return bad("body must be an array of {at: \"HH:MM:SS:FF\", column: n, name}");
        std::vector<TimecodeCue> cues;
        for (auto& jc : b) {
          TimecodeCue cue;
          auto tc = parseTimecode(jc.value("at", ""));
          if (!tc) return bad("bad timecode '" + jc.value("at", "") + "'");
          cue.at = *tc;
          cue.column = jc.value("column", 1) - 1;
          cue.name = jc.value("name", "");
          cues.push_back(cue);
        }
        ctx.apply(cmd::SetTimecodeCues{cues});
        return ok(cuesJson());
      }
    }

    // --- decks ---
    if (p[0] == "decks") {
      if (p.size() == 1 && m == "POST") {
        ctx.apply(cmd::AddDeck{parseBody(req).value("name", "")});
        return HttpResponse::json(201, json{{"deck", ctx.engine->composition().activeDeck + 1}}.dump());
      }
      const int d = p.size() >= 2 ? toIndex(p[1]) : -1;
      if (d < 0 || d >= static_cast<int>(comp.decks.size())) return notFound("no such deck");
      if (p.size() == 3 && p[2] == "select" && m == "POST") { ctx.apply(cmd::SelectDeck{d}); return ok(); }
      if (p.size() == 2 && m == "PUT") return ctx.apply(cmd::RenameDeck{d, parseBody(req).value("name", "")}) ? ok() : bad("body needs \"name\"");
      if (p.size() == 2 && m == "DELETE") return ctx.apply(cmd::RemoveDeck{d}) ? ok() : bad("cannot remove the last deck");
    }

    // --- layer groups ---
    if (p[0] == "groups") {
      if (p.size() == 1 && m == "POST") {
        const json b = parseBody(req);
        std::vector<int> layers;
        for (auto& v : b.value("layers", json::array())) layers.push_back(v.get<int>() - 1);
        if (!ctx.apply(cmd::GroupLayers{layers, b.value("name", "")})) return bad("body needs \"layers\": [1-based layer numbers]");
        return HttpResponse::json(201, json{{"group", ctx.engine->composition().groups.size()}}.dump());
      }
      const int g = p.size() >= 2 ? toIndex(p[1]) : -1;
      if (g < 0 || g >= static_cast<int>(comp.groups.size())) return notFound("no such group");
      const uint64_t gid = comp.groups[static_cast<size_t>(g)].id;
      if (p.size() == 2 && m == "PUT") {
        const json b = parseBody(req);
        if (b.contains("bypassed")) ctx.apply(cmd::SetGroupBypass{gid, b["bypassed"].get<bool>()});
        return ok();
      }
      if (p.size() == 2 && m == "DELETE") { ctx.apply(cmd::RemoveGroup{gid}); return ok(); }
    }

    // --- advanced output ---
    if (rest == "output" && m == "GET") return ok(outputToJson(comp.output));
    // --- missing media ---
    if (rest == "media/missing" && m == "GET") {
      json list = json::array();
      for (auto& f : findMissingMedia(comp)) {
        json graphs = json::array();
        for (auto& g : f.graphs) graphs.push_back(utf8(g));
        list.push_back({{"path", utf8(f.path)}, {"clips", f.clips}, {"effects", f.effects}, {"graphs", graphs}});
      }
      return ok({{"missing", list}});
    }
    if (rest == "media/relink" && m == "POST") {
      const json b = parseBody(req);
      std::map<std::filesystem::path, std::filesystem::path> map;
      if (b.contains("map"))
        for (auto& e : b["map"]) map[fromUtf8(e.value("from", ""))] = fromUtf8(e.value("to", ""));
      if (b.contains("folder")) {
        std::vector<std::filesystem::path> missing;
        for (auto& f : findMissingMedia(comp)) if (!map.count(f.path)) missing.push_back(f.path);
        for (auto& [from, to] : searchFolder(missing, fromUtf8(b["folder"].get<std::string>()))) map[from] = to;
      }
      if (map.empty() && !b.contains("folder")) return bad("body needs \"folder\" or \"map\": [{\"from\",\"to\"}]");
      json done = json::array();
      for (auto& [from, to] : map) done.push_back({{"from", utf8(from)}, {"to", utf8(to)}});
      int inGraphs = 0;
      if (!map.empty()) {
        inGraphs = relinkGraphFiles(comp, map);  // pictures / sub-graphs inside node graphs (files on disk)
        ctx.apply(cmd::RelinkMedia{map});
      }
      json still = json::array();
      for (auto& f : findMissingMedia(ctx.engine->composition())) still.push_back(utf8(f.path));
      return ok({{"relinked", done}, {"graphReferences", inGraphs}, {"stillMissing", still}});
    }
    if (rest == "output/artnet") {
      if (!ctx.artnetNodes) return notFound("Art-Net discovery is not available");
      if (m == "PUT") {
        const json b = parseBody(req);
        if (!b.contains("discover")) return bad("body needs \"discover\": true|false");
        ctx.setArtnetDiscovery(b["discover"].get<bool>());
      } else if (m != "GET") {
        return bad("GET or PUT");
      }
      json nodes = json::array();
      for (const auto& n : ctx.artnetNodes())
        nodes.push_back({{"ip", n.ip}, {"shortName", n.shortName}, {"longName", n.longName}, {"report", n.report},
                         {"mac", n.mac}, {"bindIndex", n.bindIndex}, {"style", n.style}, {"outputs", n.outputs},
                         {"inputs", n.inputs}});
      return ok({{"discover", ctx.artnetRunning && ctx.artnetRunning()}, {"nodes", nodes}});
    }
    if (rest == "output" && m == "PUT") {
      ctx.apply(cmd::SetOutput{outputFromJson(parseBody(req))});
      return ok(outputToJson(ctx.engine->composition().output));
    }

    // --- library & output ---
    if (rest == "library" && m == "GET") {
      json arr = json::array();
      if (ctx.library)
        for (auto& it : ctx.library()) arr.push_back({{"kind", it.kind}, {"name", it.name}, {"path", it.path}});
      return ok(arr);
    }
    if (rest == "output.jpg" && m == "GET") {
      const std::string w = req.queryParam("width");
      const std::string jpg = ctx.outputJpeg ? ctx.outputJpeg(w.empty() ? 640 : std::clamp(std::atoi(w.c_str()), 32, 3840)) : "";
      if (jpg.empty()) return notFound("no output yet");
      return {200, "image/jpeg", jpg, {}};
    }
    if (rest == "status" && m == "GET")
      return ok({{"fps", ctx.fps}, {"revision", ctx.engine->revision()}, {"bpm", ctx.engine->clock().bpm()}});
  } catch (const json::exception& e) {
    return bad(std::string("bad JSON: ") + e.what());
  }
  return notFound("no route for " + m + " " + req.path);
}

std::string handleWebSocketRequest(const std::string& text, ApiContext& ctx) {
  json reply = {{"type", "response"}};
  try {
    const json m = json::parse(text);
    if (!m.is_object()) throw std::runtime_error("expected an object");
    if (m.contains("id")) reply["id"] = m["id"];
    HttpRequest r;
    r.method = m.value("method", std::string("GET"));
    std::string path = m.value("path", std::string());
    if (path.rfind(kPrefix, 0) != 0) path = kPrefix + (path.rfind('/', 0) == 0 ? path.substr(1) : path);
    const size_t q = path.find('?');
    r.path = path.substr(0, q);
    if (q != std::string::npos) r.query = path.substr(q + 1);
    if (m.contains("body") && !m["body"].is_null()) r.body = m["body"].is_string() ? m["body"].get<std::string>() : m["body"].dump();
    const HttpResponse res = handleRequest(r, ctx);
    reply["status"] = res.status;
    if (res.contentType == "application/json") {
      const json body = json::parse(res.body, nullptr, false);
      reply["body"] = body.is_discarded() ? json(res.body) : body;
    } else {
      reply["body"] = nullptr;  // images are fetched over HTTP
      reply["contentType"] = res.contentType;
    }
  } catch (const std::exception& e) {
    reply["status"] = 400;
    reply["body"] = {{"error", std::string("bad WebSocket request: ") + e.what()}};
  }
  return reply.dump();
}

std::string openApiJson() {
  struct Route { const char* method; const char* path; const char* summary; const char* body; };
  static const Route routes[] = {
      {"get", "/composition", "Full composition state (layers, clips, params with paths, effects, tempo).", nullptr},
      {"put", "/composition", "Set composition options.", R"({"quantize":"off|beat|bar"})"},
      {"post", "/composition/open", "Open a .palantir file on this machine.", R"({"path":"C:/shows/set.palantir"})"},
      {"post", "/composition/save", "Save; omit path to save to the current file.", R"({"path":"C:/shows/set.palantir"})"},
      {"post", "/undo", "Undo the last edit.", nullptr},
      {"post", "/redo", "Redo.", nullptr},
      {"post", "/clear", "Stop all layers.", nullptr},
      {"post", "/next", "Trigger the next column.", nullptr},
      {"post", "/prev", "Trigger the previous column.", nullptr},
      {"get", "/tempo", "BPM and beat position.", nullptr},
      {"put", "/tempo", "Set BPM and/or turn Ableton Link on or off.", R"({"bpm":128,"link":true})"},
      {"post", "/tempo/tap", "Tap tempo.", nullptr},
      {"post", "/tempo/resync", "Make now the start of a bar.", nullptr},
      {"get", "/params", "Every parameter with its path, type, value, range and modulation source.", nullptr},
      {"get", "/params/{path}", "One parameter, e.g. /params/layers/1/opacity.", nullptr},
      {"put", "/params/{path}", "Set a parameter by value or normalized 0..1.", R"({"value":0.5} | {"normalized":0.5} | {"value":[1,0,0,1]})"},
      {"put", "/params/{path}/modifiers", "Replace a parameter's modifier stack (applied after its source, in order).", R"([{"kind":"Envelope","a":0.02,"b":0.4},{"kind":"Curve","a":2}])"},
      {"put", "/params/{path}/phase", "Set what drives a parameter.", R"({"kind":"bpm","shape":"pulse","beats":1,"from":0,"to":1} | colour/2D: {"kind":"bpm","fromValue":[1,0,0,1],"toValue":[0,0,1,1]})"},
      {"post", "/columns", "Add a column.", nullptr},
      {"post", "/columns/{m}/trigger", "Trigger every clip in column m (respects launch quantize).", nullptr},
      {"post", "/layers", "Add a layer.", nullptr},
      {"put", "/layers/{n}", "Layer settings.", R"({"blend":"screen","bypassed":false,"solo":false,"crossfade":"a|b|none","group":1,"transition":0.5,"transitionStyle":"crossfade|additive|dip|wipe","transitionPlugin":"C:/plugins/mixer.dll","blendPlugin":"C:/plugins/mixer.dll","autopilot":{"mode":"next","amount":8,"unit":"beats"}})"},
      {"get", "/timecode", "Incoming LTC timecode (when locked), detected fps, and timecode cues.", nullptr},
      {"put", "/timecode/cues", "Replace the timecode cues: trigger a column when timecode passes a time.", R"([{"at":"00:01:30:00","column":2,"name":"Drop"}])"},
      {"post", "/decks", "Add a deck (a separate set of columns and clips) and switch to it.", R"({"name":"Chorus"})"},
      {"post", "/decks/{n}/select", "Switch deck; playing clips keep playing until replaced.", nullptr},
      {"put", "/decks/{n}", "Rename a deck.", R"({"name":"Drop"})"},
      {"delete", "/decks/{n}", "Remove a deck (not the last one).", nullptr},
      {"post", "/groups", "Group layers; group opacity is the parameter groups/N/opacity.", R"({"layers":[1,2],"name":"Backgrounds"})"},
      {"put", "/groups/{n}", "Bypass a group.", R"({"bypassed":true})"},
      {"delete", "/groups/{n}", "Ungroup.", nullptr},
      {"post", "/layers/{n}/clear", "Stop layer n.", nullptr},
      {"put", "/layers/{n}/clips/{m}", "Put a clip in a cell.", R"({"path":"C:/media/loop.mov","kind":"movie|generator|spout|ndi|camera","name":"optional"})"},
      {"delete", "/layers/{n}/clips/{m}", "Remove a clip.", nullptr},
      {"post", "/layers/{n}/clips/{m}/trigger", "Play a clip.", nullptr},
      {"put", "/layers/{n}/clips/{m}/transport", "Play mode and direction.", R"({"playMode":"loop|bounce|once-hold|random-beat","reverse":false,"chaseTimecode":false,"chaseStart":"HH:MM:SS:FF","transition":{"seconds":0.5,"style":"wipe","plugin":null}})"},
      {"put", "/layers/{n}/clips/{m}/cues/{q}", "Set cue q (1-4) to seconds; negative clears.", R"({"seconds":2.5})"},
      {"post", "/layers/{n}/clips/{m}/cues/{q}", "Play the clip from cue q.", nullptr},
      {"get", "/layers/{n}/clips/{m}/thumbnail.png", "Clip thumbnail (PNG).", nullptr},
      {"post", "/effects", "Add an ISF (.fs) or FFGL (.dll) effect; returns its id.", R"({"target":"composition|layers/N|layers/N/clips/M","path":"C:/fx/zoom.fs"})"},
      {"put", "/effects/{id}", "Bypass an effect.", R"({"bypassed":true})"},
      {"post", "/effects/{id}/move", "Move an effect within its chain.", R"({"delta":-1})"},
      {"delete", "/effects/{id}", "Remove an effect.", nullptr},
      {"get", "/output", "Advanced output: screens, slices (input rect, warp grid, soft edges) and LED fixtures.", nullptr},
      {"get", "/media/missing", "Files the composition uses that are not on disk, with how many clips / effects use each.", nullptr},
      {"post", "/media/relink", "Relink missing files: search a folder (recursively, by name) and/or give explicit paths.", R"({"folder":"D:/show","map":[{"from":"C:/old/a.mov","to":"D:/show/a.mov"}]})"},
      {"get", "/output/artnet", "Art-Net nodes found by discovery (ArtPoll), with their output universes.", nullptr},
      {"put", "/output/artnet", "Turn Art-Net discovery on or off.", R"({"discover":true})"},
      {"put", "/output", "Replace the advanced output setup (same shape as GET).", R"({"screens":[{"name":"Left","width":1920,"height":1080,"slices":[{"input":[0,0,0.55,1],"grid":[1,1],"softEdge":{"right":0.1}}]}],"fixtures":[]})"},
      {"get", "/library", "Available generators, effects, movies, FFGL plugins, Spout senders, NDI sources and cameras.", nullptr},
      {"get", "/output.jpg", "Snapshot of the output (?width=640).", nullptr},
      {"get", "/status", "Frame rate and engine revision.", nullptr},
  };
  json paths = json::object();
  for (auto& r : routes) {
    json op = {{"summary", r.summary}, {"responses", {{"200", {{"description", "OK"}}}, {"400", {{"description", "Invalid request"}}}, {"404", {{"description", "Not found"}}}}}};
    if (r.body)
      op["requestBody"] = {{"content", {{"application/json", {{"schema", {{"type", "object"}}}, {"example", r.body}}}}}};
    paths[r.path][r.method] = op;
  }
  json doc = {{"openapi", "3.1.0"},
              {"info", {{"title", "Palantir REST API"}, {"version", "1.0.0"},
                        {"description", "Control Palantir over HTTP. Indices are 1-based. Parameter paths come from GET /params. "
                                        "A WebSocket at /api/v1/ws pushes {\"type\":\"state\",...} on every change and {\"type\":\"beat\",...} on every beat. "
                                        "It also takes requests: send {\"id\":1,\"method\":\"PUT\",\"path\":\"layers/1\",\"body\":{...}} and get "
                                        "{\"type\":\"response\",\"id\":1,\"status\":200,\"body\":...} back. "
                                        "If Palantir was started with an access token, send it as 'Authorization: Bearer <token>' or ?token=<token>."}}},
              {"servers", json::array({{{"url", "/api/v1"}}})},
              {"paths", paths}};
  return doc.dump(2);
}

}  // namespace palantir::api
