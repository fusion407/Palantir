#include "core/engine.h"

#include <algorithm>
#include <map>

namespace palantir::core {
namespace {

template <class... Ts> struct Overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

bool validLayer(const Composition& c, int l) { return l >= 0 && l < static_cast<int>(c.layers.size()); }
bool validColumn(const Composition& c, int col) { return col >= 0 && col < static_cast<int>(c.columns.size()); }

}  // namespace

void Engine::pushUndo(const std::string& key) {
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
  std::map<uint64_t, std::pair<int, double>> play;
  for (auto& l : comp_.layers) play[l.id] = {l.activeColumn, l.triggeredAt};
  for (auto& l : from.layers) {
    auto it = play.find(l.id);
    if (it != play.end()) { l.activeColumn = it->second.first; l.triggeredAt = it->second.second; }
    else l.activeColumn = -1;
    // A restored grid may no longer have a clip where something is playing.
    if (l.activeColumn >= static_cast<int>(l.clips.size()) ||
        (l.activeColumn >= 0 && !l.clips[static_cast<size_t>(l.activeColumn)]))
      l.activeColumn = -1;
  }
  comp_ = std::move(from);
}

bool Engine::undo() {
  if (undo_.empty()) return false;
  redo_.push_back({comp_, "", time_});
  Composition prev = std::move(undo_.back().comp);
  undo_.pop_back();
  restoreKeepingPlayState(std::move(prev));
  ++revision_;
  return true;
}

bool Engine::redo() {
  if (redo_.empty()) return false;
  undo_.push_back({comp_, "", time_});
  Composition next = std::move(redo_.back().comp);
  redo_.pop_back();
  restoreKeepingPlayState(std::move(next));
  ++revision_;
  return true;
}

bool Engine::apply(const Command& command) {
  auto& c = comp_;
  const bool ok = std::visit(
      Overloaded{
          [&](const cmd::TriggerClip& t) {
            if (!c.clipAt(t.layer, t.column)) return false;
            auto& l = c.layers[static_cast<size_t>(t.layer)];
            l.activeColumn = t.column;
            l.triggeredAt = time_;
            return true;
          },
          [&](const cmd::TriggerColumn& t) {
            if (!validColumn(c, t.column)) return false;
            // Arena-style: layers with a clip in this column start it; empty cells stop the layer.
            for (int i = 0; i < static_cast<int>(c.layers.size()); ++i) {
              auto& l = c.layers[static_cast<size_t>(i)];
              if (c.clipAt(i, t.column)) { l.activeColumn = t.column; l.triggeredAt = time_; }
              else l.activeColumn = -1;
            }
            return true;
          },
          [&](const cmd::ClearLayer& t) {
            if (!validLayer(c, t.layer)) return false;
            c.layers[static_cast<size_t>(t.layer)].activeColumn = -1;
            return true;
          },
          [&](const cmd::ClearAll&) {
            for (auto& l : c.layers) l.activeColumn = -1;
            return true;
          },
          [&](const cmd::AssignClip& a) {
            if (!validLayer(c, a.layer) || !validColumn(c, a.column)) return false;
            pushUndo("");
            Clip clip;
            clip.id = c.newId();
            clip.name = a.name.empty() ? a.source.path.stem().string() : a.name;
            clip.source = a.source;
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
            pushUndo("opacity:" + std::to_string(c.layers[static_cast<size_t>(s.layer)].id));
            c.layers[static_cast<size_t>(s.layer)].opacity = std::clamp(s.value, 0.f, 1.f);
            return true;
          },
          [&](const cmd::SetLayerBlend& s) {
            if (!validLayer(c, s.layer)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].blend = s.mode;
            return true;
          },
          [&](const cmd::SetLayerBypass& s) {
            if (!validLayer(c, s.layer)) return false;
            pushUndo("");
            c.layers[static_cast<size_t>(s.layer)].bypassed = s.bypassed;
            return true;
          },
          [&](const cmd::SetMasterOpacity& s) {
            pushUndo("master");
            c.masterOpacity = std::clamp(s.value, 0.f, 1.f);
            return true;
          },
          [&](const cmd::AddLayer&) {
            pushUndo("");
            Layer l;
            l.id = c.newId();
            l.name = "Layer " + std::to_string(c.layers.size() + 1);
            l.clips.resize(c.columns.size());
            c.layers.push_back(std::move(l));
            return true;
          },
          [&](const cmd::AddColumn&) {
            pushUndo("");
            c.columns.push_back({c.newId(), "Column " + std::to_string(c.columns.size() + 1)});
            for (auto& l : c.layers) l.clips.resize(c.columns.size());
            return true;
          },
      },
      command);
  if (ok) ++revision_;
  return ok;
}

}  // namespace palantir::core
