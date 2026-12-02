#include "core/engine.h"

#include "core/ffgl_meta.h"
#include "core/media_relink.h"
#include "core/sources.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace palantir::core {
namespace {

bool isMixerPlugin(const std::filesystem::path& p) {
  FfglInfo info;
  std::string err;
  return queryFfgl(p, info, err) && info.type == ffgl::FF_MIXER;
}

template <class... Ts> struct Overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

bool validLayer(const Composition& c, int l) { return l >= 0 && l < static_cast<int>(c.layers.size()); }
bool validColumn(const Composition& c, int col) { return col >= 0 && col < static_cast<int>(c.columns.size()); }

}  // namespace

// ---- lookup -------------------------------------------------------------------

Param* Engine::findParamMut(uint64_t id) {
  Param* found = nullptr;
  forEachParam(comp_, [&](Param& p) { if (p.id == id) found = &p; });
  return found;
}

const Param* Engine::findParam(uint64_t id) const { return const_cast<Engine*>(this)->findParamMut(id); }

std::vector<Effect>* Engine::effectsOfMut(const Target& t) {
  switch (t.kind) {
    case Target::Kind::Composition: return &comp_.effects;
    case Target::Kind::Layer: return validLayer(comp_, t.layer) ? &comp_.layers[static_cast<size_t>(t.layer)].effects : nullptr;
    case Target::Kind::Clip: {
      Clip* c = comp_.clipAt(t.layer, t.column);
      return c ? &c->effects : nullptr;
    }
  }
  return nullptr;
}

const std::vector<Effect>* Engine::effectsOf(const Target& t) const { return const_cast<Engine*>(this)->effectsOfMut(t); }

std::vector<Effect>* Engine::chainContaining(uint64_t effectId, size_t& index) {
  auto search = [&](std::vector<Effect>& fx) -> bool {
    for (size_t i = 0; i < fx.size(); ++i) if (fx[i].id == effectId) { index = i; return true; }
    return false;
  };
  if (search(comp_.effects)) return &comp_.effects;
  for (auto& l : comp_.layers) {
    if (search(l.effects)) return &l.effects;
    for (auto& slot : l.clips) if (slot && search(slot->effects)) return &slot->effects;
  }
  return nullptr;
}

const Effect* Engine::findEffect(uint64_t id) const {
  size_t i = 0;
  auto* chain = const_cast<Engine*>(this)->chainContaining(id, i);
  return chain ? &(*chain)[i] : nullptr;
}

// ---- undo ----------------------------------------------------------------------

void Engine::pushUndo(const std::string& key) {
  ++editRevision_;
  // Coalesce continuous gestures (e.g. dragging a slider) into one undo step.
  if (!key.empty() && !undo_.empty() && undo_.back().key == key && time_ - undo_.back().at < 1.0) {
    undo_.back().at = time_;
    return;
  }
  undo_.push_back({comp_, key, time_});
  if (undo_.size() > kMaxUndo) undo_.pop_front();
  redo_.clear();
}

void Engine::restoreKeepingPlayState(Composition from) {
  struct Play { int col, prevCol; double trig, offset, prevTrig, prevOffset, transStart; float fadeSec; TransitionStyle fadeStyle; std::filesystem::path fadePlugin; std::optional<Clip> held; };
  std::map<uint64_t, Play> play;
  for (auto& l : comp_.layers) {
    std::optional<Clip> held = l.held;
    // A grid clip that is playing survives an undo that changes decks: hold it.
    if (l.activeColumn >= 0 && l.activeColumn < static_cast<int>(l.clips.size()) && l.clips[static_cast<size_t>(l.activeColumn)])
      held = *l.clips[static_cast<size_t>(l.activeColumn)];
    play[l.id] = {l.activeColumn, l.prevColumn, l.triggeredAt, l.startOffset, l.prevTriggeredAt, l.prevStartOffset,
                  l.transitionStart, l.fadeSeconds, l.fadeStyle, l.fadePlugin, held};
  }
  auto valid = [](const Layer& l, int col) {
    return col >= 0 && col < static_cast<int>(l.clips.size()) && l.clips[static_cast<size_t>(col)];
  };
  for (auto& l : from.layers) {
    auto it = play.find(l.id);
    if (it != play.end()) {
      const Play& p = it->second;
      l.activeColumn = p.col; l.triggeredAt = p.trig; l.startOffset = p.offset;
      l.prevColumn = p.prevCol; l.prevTriggeredAt = p.prevTrig; l.prevStartOffset = p.prevOffset;
      l.transitionStart = p.transStart;
      l.fadeSeconds = p.fadeSec;
      l.fadeStyle = p.fadeStyle;
      l.fadePlugin = p.fadePlugin;
      l.held = p.held;
      // Same clip still at the same cell? Keep playing it from the grid; otherwise hold it.
      if (l.activeColumn >= 0 && !(valid(l, l.activeColumn) && p.held && l.clips[static_cast<size_t>(l.activeColumn)]->id == p.held->id))
        l.activeColumn = p.held ? kHeld : -1;
      if (l.activeColumn >= 0) l.held.reset();
    } else {
      l.activeColumn = l.prevColumn = -1;
    }
    // A restored grid may no longer have a clip where something is playing.
    if (l.activeColumn != kHeld && !valid(l, l.activeColumn)) l.activeColumn = -1;
    if (l.activeColumn == kHeld && !l.held) l.activeColumn = -1;
    if (!valid(l, l.prevColumn)) l.prevColumn = -1;
  }
  comp_ = std::move(from);
  pending_.clear();
}

bool Engine::undo() {
  if (undo_.empty()) return false;
  redo_.push_back({comp_, "", time_});
  Composition prev = std::move(undo_.back().comp);
  undo_.pop_back();
  restoreKeepingPlayState(std::move(prev));
  ++revision_;
  ++editRevision_;
  return true;
}

bool Engine::redo() {
  if (redo_.empty()) return false;
  undo_.push_back({comp_, "", time_});
  Composition next = std::move(redo_.back().comp);
  redo_.pop_back();
  restoreKeepingPlayState(std::move(next));
  ++revision_;
  ++editRevision_;
  return true;
}

// ---- triggering ---------------------------------------------------------------

bool Engine::startClip(int layer, int column, double at, double offset) {
  const Clip* incoming = comp_.clipAt(layer, column);
  if (!incoming) return false;
  auto& l = comp_.layers[static_cast<size_t>(layer)];
  // The transition into this clip: its own, or the layer's.
  const float secs = incoming->ownTransition ? incoming->transitionSeconds : l.transitionSeconds;
  const TransitionStyle style = incoming->ownTransition ? incoming->transitionStyle : l.transitionStyle;
  if (secs > 0.f && l.activeColumn >= 0 && l.activeColumn != column) {
    l.prevColumn = l.activeColumn;
    l.prevTriggeredAt = l.triggeredAt;
    l.prevStartOffset = l.startOffset;
    l.transitionStart = at;
    l.fadeSeconds = secs;
    l.fadeStyle = style;
    l.fadePlugin = incoming->ownTransition ? incoming->transitionPlugin : l.transitionPlugin;
  } else {
    l.prevColumn = -1;
    l.transitionStart = -1;
  }
  l.activeColumn = column;
  l.triggeredAt = at;
  l.startOffset = offset;
  l.held.reset();
  return true;
}

void Engine::switchDeck(int deck) {
  auto& c = comp_;
  if (deck == c.activeDeck || deck < 0 || deck >= static_cast<int>(c.decks.size())) return;
  // Stash the active deck's grid.
  Deck& from = c.decks[static_cast<size_t>(c.activeDeck)];
  from.columns = c.columns;
  from.clips.clear();
  for (auto& l : c.layers) {
    from.clips[l.id] = l.clips;
    // Keep what is playing: it becomes a held clip until the layer is retriggered or cleared.
    if (l.activeColumn >= 0 && l.activeColumn < static_cast<int>(l.clips.size()) && l.clips[static_cast<size_t>(l.activeColumn)]) {
      l.held = *l.clips[static_cast<size_t>(l.activeColumn)];
      l.activeColumn = kHeld;
    }
    l.prevColumn = -1;
    l.transitionStart = -1;
  }
  // Load the target deck's grid.
  Deck& to = c.decks[static_cast<size_t>(deck)];
  c.columns = to.columns.empty() ? c.columns : to.columns;
  if (to.columns.empty())  // never used: same number of fresh columns
    for (auto& col : c.columns) col = {c.newId(), col.name};
  for (auto& l : c.layers) {
    auto it = to.clips.find(l.id);
    l.clips = it != to.clips.end() ? it->second : std::vector<std::optional<Clip>>{};
    l.clips.resize(c.columns.size());
  }
  to.columns.clear();
  to.clips.clear();
  c.activeDeck = deck;
  pending_.clear();
  lastColumn_ = -1;
}

int Engine::stepColumn(int delta) const {
  const int n = static_cast<int>(comp_.columns.size());
  if (n == 0) return -1;
  const int from = lastColumn_ < 0 ? (delta > 0 ? -1 : 0) : lastColumn_;
  return ((from + delta) % n + n) % n;
}

void Engine::runAutopilot(double now) {
  for (int li = 0; li < static_cast<int>(comp_.layers.size()); ++li) {
    auto& l = comp_.layers[static_cast<size_t>(li)];
    const Autopilot& ap = l.autopilot;
    if (ap.mode == AutopilotMode::Off || l.activeColumn < 0 || ap.amount <= 0.f) continue;
    const double due = ap.inBeats ? clock_.timeAtBeat(clock_.beatsAt(l.triggeredAt) + ap.amount)
                                  : l.triggeredAt + ap.amount;
    if (now < due) continue;
    std::vector<int> candidates;
    const int n = static_cast<int>(l.clips.size());
    if (ap.mode == AutopilotMode::Next) {
      for (int k = 1; k <= n; ++k) {
        const int c = (l.activeColumn + k) % n;
        if (l.clips[static_cast<size_t>(c)]) { candidates.push_back(c); break; }
      }
    } else {
      for (int c = 0; c < n; ++c)
        if (l.clips[static_cast<size_t>(c)] && c != l.activeColumn) candidates.push_back(c);
      if (candidates.empty()) candidates.push_back(l.activeColumn);
    }
    if (candidates.empty()) continue;
    rng_ ^= rng_ << 13; rng_ ^= rng_ >> 7; rng_ ^= rng_ << 17;  // xorshift64
    const int next = candidates[static_cast<size_t>(rng_ % candidates.size())];
    // Start exactly on the boundary so autopilot stays in time with the music.
    if (next == l.activeColumn) { l.triggeredAt = due; l.startOffset = 0; }
    else startClip(li, next, due);
    ++revision_;
  }
}

bool Engine::startColumn(int column, double at) {
  if (!validColumn(comp_, column)) return false;
  // Arena-style: layers with a clip in this column start it; empty cells stop the layer.
  for (int i = 0; i < static_cast<int>(comp_.layers.size()); ++i) {
    if (comp_.clipAt(i, column)) startClip(i, column, at);
    else { comp_.layers[static_cast<size_t>(i)].activeColumn = -1; comp_.layers[static_cast<size_t>(i)].held.reset(); }
  }
  return true;
}

bool Engine::queueOrRun(int layer, int column) {
  if (layer >= 0 ? !comp_.clipAt(layer, column) : !validColumn(comp_, column)) return false;
  const double grid = quantizeBeats(comp_.quantize);
  if (layer < 0) lastColumn_ = column;
  if (grid <= 0) return layer >= 0 ? startClip(layer, column, time_) : startColumn(column, time_);
  const double b = clock_.beatsAt(time_);
  double at = std::ceil(b / grid - 1e-9) * grid;
  // Replace any pending trigger for the same layer (or any column trigger).
  std::erase_if(pending_, [&](const PendingTrigger& p) { return p.layer == layer; });
  pending_.push_back({layer, column, at});
  return true;
}

void Engine::tick(double now) {
  time_ = now;
  runAutopilot(now);
  if (pending_.empty()) return;
  const double b = clock_.beatsAt(now);
  bool fired = false;
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (it->atBeat <= b + 1e-9) {
      const double at = clock_.timeAtBeat(it->atBeat);  // start exactly on the grid
      if (it->layer >= 0) startClip(it->layer, it->column, at); else startColumn(it->column, at);
      it = pending_.erase(it);
      fired = true;
    } else {
      ++it;
    }
  }
  if (fired) ++revision_;
}

// ---- apply ---------------------------------------------------------------------

bool Engine::apply(const Command& command) {
  auto& c = comp_;
  const bool ok = std::visit(
      Overloaded{
          [&](const cmd::TriggerClip& t) { return queueOrRun(t.layer, t.column); },
          [&](const cmd::TriggerColumn& t) { return queueOrRun(-1, t.column); },
          [&](const cmd::ClearLayer& t) {
            if (!validLayer(c, t.layer)) return false;
            c.layers[static_cast<size_t>(t.layer)].activeColumn = -1;
            c.layers[static_cast<size_t>(t.layer)].held.reset();
            std::erase_if(pending_, [&](const PendingTrigger& p) { return p.layer == t.layer; });
            return true;
          },
          [&](const cmd::ClearAll&) {
            for (auto& l : c.layers) { l.activeColumn = -1; l.held.reset(); }
            pending_.clear();
            return true;
          },
          [&](const cmd::SetBpm& s) { clock_.setBpm(s.bpm, time_); return true; },
          [&](const cmd::TapTempo&) { clock_.tap(time_); return true; },
          [&](const cmd::NudgeBeats& n) { clock_.nudge(n.beats, time_); return true; },
          [&](const cmd::Resync&) { clock_.resync(time_); return true; },
          [&](const cmd::RelinkMedia& r) {
            Composition probe = c;
            if (relinkMedia(probe, r.map) == 0) return false;
            pushUndo("");
            relinkMedia(c, r.map);
            return true;
          },
          [&](const cmd::SyncClock& s) {
            // Runs every frame while Link is on: only a tempo change counts as a state change.
            const bool tempoChanged = std::abs(s.bpm - clock_.bpm()) > 0.01;
            clock_.align(s.bpm, s.beats, time_);
            return tempoChanged;
          },
          [&](const cmd::NextColumn&) { const int col = stepColumn(1); return col >= 0 && queueOrRun(-1, col); },
          [&](const cmd::PrevColumn&) { const int col = stepColumn(-1); return col >= 0 && queueOrRun(-1, col); },
          [&](const cmd::JumpToCue& j) {
            const Clip* clip = c.clipAt(j.layer, j.column);
            if (!clip || j.slot < 0 || j.slot >= kCueSlots || clip->cues[j.slot] < 0) return false;
            auto& l = c.layers[static_cast<size_t>(j.layer)];
            if (l.activeColumn == j.column) {  // jump within the playing clip: no transition
              l.triggeredAt = time_;
              l.startOffset = clip->cues[j.slot];
              return true;
            }
            return startClip(j.layer, j.column, time_, clip->cues[j.slot]);
          },
          [&](const cmd::AssignClip& a) {
            if (!validLayer(c, a.layer) || !validColumn(c, a.column)) return false;
            pushUndo("");
            Clip clip;
            clip.id = c.newId();
            clip.name = a.name.empty() ? a.source.path.stem().string() : a.name;
            clip.source = a.source;
            clip.speed = makeFloatParam(c.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
            clip.volume = makeFloatParam(c.newId(), "volume", "Volume", 1.f, 0.f, 1.f);
            if (a.source.kind == SourceKind::Generator) {
              std::string err;
              sourceParams(a.source.path, c, clip.params, false, err);
            }
            c.layers[static_cast<size_t>(a.layer)].clips[static_cast<size_t>(a.column)] = std::move(clip);
            return true;
          },
          [&](const cmd::RemoveClip& r) {
            if (!c.clipAt(r.layer, r.column)) return false;
            pushUndo("");
            auto& l = c.layers[static_cast<size_t>(r.layer)];
            l.clips[static_cast<size_t>(r.column)].reset();
            if (l.activeColumn == r.column) l.activeColumn = -1;
            return true;
          },
          [&](const cmd::MoveClip& m) {
            if (!c.clipAt(m.fromLayer, m.fromColumn) || !validLayer(c, m.toLayer) || !validColumn(c, m.toColumn))
              return false;
            if (m.fromLayer == m.toLayer && m.fromColumn == m.toColumn) return false;
            pushUndo("");
            auto& from = c.layers[static_cast<size_t>(m.fromLayer)];
            auto& to = c.layers[static_cast<size_t>(m.toLayer)];
            std::swap(from.clips[static_cast<size_t>(m.fromColumn)], to.clips[static_cast<size_t>(m.toColumn)]);
            if (from.activeColumn == m.fromColumn && !from.clips[static_cast<size_t>(m.fromColumn)])
              from.activeColumn = -1;
            return true;
          },
          [&](const cmd::SetLayerOpacity& s) {
            if (!validLayer(c, s.layer)) return false;
            auto& p = c.layers[static_cast<size_t>(s.layer)].opacity;
            pushUndo("param:" + std::to_string(p.id));
            p.value[0] = std::clamp(s.value, 0.f, 1.f);
            return true;
          },
          [&](const cmd::SetLayerBlend& s) {
            if (!validLayer(c, s.layer)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].blend = s.mode;
            return true;
          },
          [&](const cmd::SetLayerBlendPlugin& s) {
            if (!validLayer(c, s.layer)) return false;
            Layer& l = c.layers[static_cast<size_t>(s.layer)];
            if (l.blendPlugin == s.plugin) return false;
            std::vector<Param> params;
            if (!s.plugin.empty()) {
              FfglInfo info;
              std::string err;
              if (!queryFfgl(s.plugin, info, err) || info.type != ffgl::FF_MIXER) return false;
              params = paramsFromFfgl(info, c);
              for (auto& p : params)  // switching between versions of a plugin keeps matching settings
                for (auto& old : l.blendParams)
                  if (old.name == p.name && old.type == p.type) { std::copy(old.value, old.value + 4, p.value); p.phase = old.phase; p.modifiers = old.modifiers; }
            }
            pushUndo("");
            Layer& layer = c.layers[static_cast<size_t>(s.layer)];
            layer.blendPlugin = s.plugin;
            layer.blendParams = std::move(params);
            return true;
          },
          [&](const cmd::SetLayerBypass& s) {
            if (!validLayer(c, s.layer)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].bypassed = s.bypassed;
            return true;
          },
          [&](const cmd::SetMasterOpacity& s) {
            pushUndo("param:" + std::to_string(c.master.id));
            c.master.value[0] = std::clamp(s.value, 0.f, 1.f);
            return true;
          },
          [&](const cmd::AddLayer&) {
            pushUndo("");
            c.layers.push_back(makeLayer(c, "Layer " + std::to_string(c.layers.size() + 1), c.columns.size()));
            return true;
          },
          [&](const cmd::AddColumn&) {
            pushUndo("");
            c.columns.push_back({c.newId(), "Column " + std::to_string(c.columns.size() + 1)});
            for (auto& l : c.layers) l.clips.resize(c.columns.size());
            return true;
          },
          [&](const cmd::SetParam& s) {
            if (!findParamMut(s.param)) return false;
            pushUndo("param:" + std::to_string(s.param));
            Param* p = findParamMut(s.param);  // re-find: pushUndo copied, pointers stay valid but be explicit
            const float lo = std::min(p->min, p->max), hi = std::max(p->min, p->max);
            const bool scalar = p->type == ParamType::Float || p->type == ParamType::Int || p->type == ParamType::Bool;
            for (int i = 0; i < 4; ++i) p->value[i] = scalar && i == 0 ? std::clamp(s.value[i], lo, hi) : s.value[i];
            if (p->type == ParamType::Int) p->value[0] = std::round(p->value[0]);
            return true;
          },
          [&](const cmd::SetPhase& s) {
            if (!findParamMut(s.param)) return false;
            pushUndo("phase:" + std::to_string(s.param));
            findParamMut(s.param)->phase = s.phase;
            return true;
          },
          [&](const cmd::SetModifiers& s) {
            Param* p = findParamMut(s.param);
            if (!p || !p->animatable() || s.modifiers.size() > kMaxModifiers || p->modifiers == s.modifiers) return false;
            pushUndo("mods:" + std::to_string(s.param));  // slider drags merge into one undo step
            findParamMut(s.param)->modifiers = s.modifiers;
            return true;
          },
          [&](const cmd::AddEffect& a) {
            auto* chain = effectsOfMut(a.target);
            if (!chain) return false;
            std::string err, pluginName;
            std::vector<Param> params;
            if (!sourceParams(a.path, c, params, true, err, &pluginName)) return false;
            pushUndo("");
            chain = effectsOfMut(a.target);
            Effect e;
            e.id = c.newId();
            e.name = !pluginName.empty() ? pluginName : a.path.stem().string();
            e.path = a.path;
            e.mix = makeFloatParam(c.newId(), "mix", "Mix", 1.f, 0.f, 1.f);
            e.params = std::move(params);
            chain->push_back(std::move(e));
            return true;
          },
          [&](const cmd::RemoveEffect& r) {
            size_t i = 0;
            if (!chainContaining(r.effect, i)) return false;
            pushUndo("");
            auto* chain = chainContaining(r.effect, i);
            chain->erase(chain->begin() + static_cast<std::ptrdiff_t>(i));
            return true;
          },
          [&](const cmd::MoveEffect& m) {
            size_t i = 0;
            auto* chain = chainContaining(m.effect, i);
            if (!chain) return false;
            const long j = static_cast<long>(i) + m.delta;
            if (j < 0 || j >= static_cast<long>(chain->size())) return false;
            pushUndo("");
            chain = chainContaining(m.effect, i);
            std::swap((*chain)[i], (*chain)[static_cast<size_t>(j)]);
            return true;
          },
          [&](const cmd::SetEffectBypass& s) {
            size_t i = 0;
            if (!chainContaining(s.effect, i)) return false;
            pushUndo("");
            (*chainContaining(s.effect, i))[i].bypassed = s.bypassed;
            return true;
          },
          [&](const cmd::SetQuantize& q) {
            pushUndo("");
            c.quantize = q.quantize;
            return true;
          },
          [&](const cmd::SetClipPlayMode& m) {
            if (!c.clipAt(m.layer, m.column)) return false;
            pushUndo("");
            c.clipAt(m.layer, m.column)->playMode = m.mode;
            return true;
          },
          [&](const cmd::SetClipReverse& r) {
            if (!c.clipAt(r.layer, r.column)) return false;
            pushUndo("");
            c.clipAt(r.layer, r.column)->reverse = r.reverse;
            return true;
          },
          [&](const cmd::SetClipChase& s) {
            Clip* clip = c.clipAt(s.layer, s.column);
            if (!clip || (clip->chaseTimecode == s.enabled && clip->chaseStart == s.start)) return false;
            pushUndo("");
            clip->chaseTimecode = s.enabled;
            clip->chaseStart = s.start;
            return true;
          },
          [&](const cmd::SetCue& q) {
            if (!c.clipAt(q.layer, q.column) || q.slot < 0 || q.slot >= kCueSlots) return false;
            pushUndo("");
            c.clipAt(q.layer, q.column)->cues[q.slot] = q.seconds < 0 ? -1 : q.seconds;
            return true;
          },
          [&](const cmd::SetLayerTransition& t) {
            if (!validLayer(c, t.layer)) return false;
            pushUndo("transition:" + std::to_string(c.layers[static_cast<size_t>(t.layer)].id));
            c.layers[static_cast<size_t>(t.layer)].transitionSeconds = std::clamp(t.seconds, 0.f, 30.f);
            return true;
          },
          [&](const cmd::SetLayerTransitionStyle& t) {
            if (!validLayer(c, t.layer) || c.layers[static_cast<size_t>(t.layer)].transitionStyle == t.style) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(t.layer)].transitionStyle = t.style;
            return true;
          },
          [&](const cmd::SetLayerTransitionPlugin& t) {
            if (!validLayer(c, t.layer) || c.layers[static_cast<size_t>(t.layer)].transitionPlugin == t.plugin) return false;
            if (!t.plugin.empty() && !isMixerPlugin(t.plugin)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(t.layer)].transitionPlugin = t.plugin;
            return true;
          },
          [&](const cmd::SetClipTransition& t) {
            Clip* clip = c.clipAt(t.layer, t.column);
            if (!clip) return false;
            if (!t.plugin.empty() && t.plugin != clip->transitionPlugin && !isMixerPlugin(t.plugin)) return false;
            const float secs = std::clamp(t.seconds, 0.f, 30.f);
            if (clip->ownTransition == t.own && clip->transitionSeconds == secs && clip->transitionStyle == t.style &&
                clip->transitionPlugin == t.plugin)
              return false;
            pushUndo("cliptrans:" + std::to_string(clip->id));  // slider drags merge
            clip = c.clipAt(t.layer, t.column);
            clip->ownTransition = t.own;
            clip->transitionSeconds = secs;
            clip->transitionStyle = t.style;
            clip->transitionPlugin = t.plugin;
            return true;
          },
          [&](const cmd::SetOutput& o) {
            if (o.output == c.output) return true;
            pushUndo("output");
            c.output = o.output;
            for (auto& sc : c.output.screens) {
              if (!sc.id) sc.id = c.newId();
              sc.width = std::clamp(sc.width, 16, 8192);
              sc.height = std::clamp(sc.height, 16, 8192);
              for (auto& sl : sc.slices) {
                if (!sl.id) sl.id = c.newId();
                if (sl.points.size() != static_cast<size_t>((sl.gridCols + 1) * (sl.gridRows + 1))) resetWarp(sl, sl.gridCols, sl.gridRows);
                if (sl.mask.size() > kMaxMaskPoints) sl.mask.resize(kMaxMaskPoints);
              }
            }
            for (auto& f : c.output.fixtures) {
              if (!f.id) f.id = c.newId();
              f.pixels = std::clamp(f.pixels, 0, 170 * 64);
            }
            return true;
          },
          [&](const cmd::SetLayerSolo& s) {
            if (!validLayer(c, s.layer)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].solo = s.solo;
            return true;
          },
          [&](const cmd::SetLayerCrossfade& s) {
            if (!validLayer(c, s.layer)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].crossfade = s.side;
            return true;
          },
          [&](const cmd::SetCrossfadeCurve& s) {
            pushUndo("");
            c.crossfadeCurve = s.curve;
            return true;
          },
          [&](const cmd::GroupLayers& g) {
            if (g.layers.empty()) return false;
            for (int l : g.layers) if (!validLayer(c, l)) return false;
            pushUndo("");
            LayerGroup grp = makeGroup(c, g.name.empty() ? "Group " + std::to_string(c.groups.size() + 1) : g.name);
            for (int l : g.layers) c.layers[static_cast<size_t>(l)].group = grp.id;
            c.groups.push_back(std::move(grp));
            return true;
          },
          [&](const cmd::SetLayerGroup& s) {
            if (!validLayer(c, s.layer) || (s.group && !c.groupById(s.group))) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].group = s.group;
            return true;
          },
          [&](const cmd::SetGroupBypass& s) {
            for (auto& g : c.groups)
              if (g.id == s.group) { pushUndo(""); g.bypassed = s.bypassed; return true; }
            return false;
          },
          [&](const cmd::RemoveGroup& r) {
            auto it = std::find_if(c.groups.begin(), c.groups.end(), [&](const LayerGroup& g) { return g.id == r.group; });
            if (it == c.groups.end()) return false;
            pushUndo("");
            for (auto& l : c.layers) if (l.group == r.group) l.group = 0;
            c.groups.erase(it);
            return true;
          },
          [&](const cmd::AddDeck& d) {
            pushUndo("");
            Deck deck{c.newId(), d.name.empty() ? "Deck " + std::to_string(c.decks.size() + 1) : d.name, {}, {}};
            c.decks.push_back(std::move(deck));
            switchDeck(static_cast<int>(c.decks.size()) - 1);
            return true;
          },
          [&](const cmd::SelectDeck& s) {
            if (s.deck < 0 || s.deck >= static_cast<int>(c.decks.size())) return false;
            if (s.deck == c.activeDeck) return true;
            pushUndo("");
            switchDeck(s.deck);
            return true;
          },
          [&](const cmd::RenameDeck& r) {
            if (r.deck < 0 || r.deck >= static_cast<int>(c.decks.size()) || r.name.empty()) return false;
            pushUndo("");
            c.decks[static_cast<size_t>(r.deck)].name = r.name;
            return true;
          },
          [&](const cmd::RemoveDeck& r) {
            if (r.deck < 0 || r.deck >= static_cast<int>(c.decks.size()) || c.decks.size() < 2) return false;
            pushUndo("");
            if (r.deck == c.activeDeck) switchDeck(r.deck == 0 ? 1 : r.deck - 1);
            c.decks.erase(c.decks.begin() + r.deck);
            if (c.activeDeck > r.deck) --c.activeDeck;
            return true;
          },
          [&](const cmd::RefreshSourceParams& r) {
            bool any = false;
            std::string err;
            auto effects = [&](std::vector<Effect>& fx) {
              for (auto& e : fx) if (e.path == r.path) any |= refreshParams(r.path, c, e.params, err);
            };
            auto clip = [&](std::optional<Clip>& slot) {
              if (!slot) return;
              if (slot->source.kind == SourceKind::Generator && slot->source.path == r.path)
                any |= refreshParams(r.path, c, slot->params, err);
              effects(slot->effects);
            };
            effects(c.effects);
            for (auto& l : c.layers) { effects(l.effects); for (auto& s : l.clips) clip(s); }
            for (auto& d : c.decks) for (auto& [lid, slots] : d.clips) for (auto& s : slots) clip(s);
            return any;
          },
          [&](const cmd::SetTimecodeCues& t) {
            if (t.cues == c.timecodeCues) return true;
            pushUndo("tccues");
            c.timecodeCues = t.cues;
            for (auto& cue : c.timecodeCues) if (!cue.id) cue.id = c.newId();
            std::sort(c.timecodeCues.begin(), c.timecodeCues.end(), [](const TimecodeCue& a, const TimecodeCue& b) {
              return a.at.toSeconds(30) < b.at.toSeconds(30);
            });
            return true;
          },
          [&](const cmd::SetAutopilot& a) {
            if (!validLayer(c, a.layer)) return false;
            pushUndo("autopilot:" + std::to_string(c.layers[static_cast<size_t>(a.layer)].id));
            Autopilot ap = a.autopilot;
            ap.amount = std::clamp(ap.amount, 0.25f, 3600.f);
            c.layers[static_cast<size_t>(a.layer)].autopilot = ap;
            return true;
          },
      },
      command);
  if (ok) ++revision_;
  return ok;
}

}  // namespace palantir::core
