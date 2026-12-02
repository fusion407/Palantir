#include "core/media_relink.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "core/graph.h"
#include "core/sources.h"
#include <string>

namespace fs = std::filesystem;

namespace palantir::core {
using namespace palantir::core::graph;
namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return s;
}
std::string lowerName(const fs::path& p) { return lower(p.filename().string()); }

// How many trailing folder names two paths share above the file name (case-insensitive).
int sharedParents(const fs::path& a, const fs::path& b) {
  std::vector<std::string> pa, pb;
  for (auto& part : a.parent_path()) pa.push_back(lower(part.string()));
  for (auto& part : b.parent_path()) pb.push_back(lower(part.string()));
  int n = 0;
  while (n < static_cast<int>(pa.size()) && n < static_cast<int>(pb.size()) &&
         pa[pa.size() - 1 - n] == pb[pb.size() - 1 - n])
    ++n;
  return n;
}

// The graph files the composition uses directly (clips and effects), that exist.
std::vector<fs::path> graphFilesOf(Composition& c) {
  std::set<fs::path> out;
  std::error_code ec;
  auto add = [&](const fs::path& p) { if (isGraphFile(p) && fs::exists(p, ec)) out.insert(p); };
  forEachClip(c, [&](Clip& cl) { if (cl.source.kind == SourceKind::Generator) add(cl.source.path); });
  auto fxs = [&](std::vector<Effect>& fx) { for (auto& e : fx) add(e.path); };
  fxs(c.effects);
  for (auto& l : c.layers) fxs(l.effects);
  forEachClip(c, [&](Clip& cl) { fxs(cl.effects); });
  return {out.begin(), out.end()};
}

// Walks graph files and the sub-graphs they use (each once): fn(graphFile, graph).
void forEachGraph(const std::vector<fs::path>& roots, const std::function<void(const fs::path&, Graph&)>& fn) {
  std::set<fs::path> seen;
  std::vector<fs::path> todo = roots;
  std::error_code ec;
  while (!todo.empty()) {
    const fs::path file = todo.back();
    todo.pop_back();
    if (!seen.insert(file).second) continue;
    Graph g;
    std::string err;
    if (!loadGraph(file, g, err)) continue;
    fn(file, g);
    for (auto& n : g.nodes)
      if (n.type == "subgraph" && !n.file.empty()) {
        const fs::path sub = resolveNodeFile(file, n.file);
        if (fs::exists(sub, ec)) todo.push_back(sub);
      }
  }
}

bool fileBased(const Clip& c) { return c.source.kind == SourceKind::Generator || c.source.kind == SourceKind::Movie; }

template <class Fn>
void forEachEffectList(Composition& c, Fn&& fn) {
  fn(c.effects);
  for (auto& l : c.layers) fn(l.effects);
  forEachClip(c, [&](Clip& cl) { fn(cl.effects); });
}

}  // namespace

void forEachClip(Composition& c, const std::function<void(Clip&)>& fn) {
  for (auto& l : c.layers) {
    for (auto& slot : l.clips)
      if (slot) fn(*slot);
    if (l.held) fn(*l.held);
  }
  for (auto& d : c.decks)
    for (auto& [layer, clips] : d.clips)
      for (auto& slot : clips)
        if (slot) fn(*slot);
}

std::vector<MissingFile> findMissingMedia(const Composition& comp) {
  Composition& c = const_cast<Composition&>(comp);  // read-only walk
  std::map<fs::path, MissingFile> out;
  std::map<fs::path, bool> exists;  // each path is checked once
  auto missing = [&](const fs::path& p) {
    if (p.empty()) return false;
    auto [it, fresh] = exists.try_emplace(p, false);
    if (fresh) {
      std::error_code ec;
      it->second = fs::exists(p, ec);
    }
    return !it->second;
  };
  forEachClip(c, [&](Clip& cl) {
    if (fileBased(cl) && missing(cl.source.path)) {
      auto& m = out[cl.source.path];
      m.path = cl.source.path;
      ++m.clips;
    }
  });
  forEachEffectList(c, [&](std::vector<Effect>& fx) {
    for (auto& e : fx)
      if (missing(e.path)) {
        auto& m = out[e.path];
        m.path = e.path;
        ++m.effects;
      }
  });
  // Inside node graphs: pictures and sub-graphs.
  forEachGraph(graphFilesOf(c), [&](const fs::path& file, Graph& g) {
    for (auto& n : g.nodes) {
      if (n.file.empty()) continue;
      const fs::path p = resolveNodeFile(file, n.file);
      if (!missing(p)) continue;
      auto& m = out[p];
      m.path = p;
      if (std::find(m.graphs.begin(), m.graphs.end(), file) == m.graphs.end()) m.graphs.push_back(file);
    }
  });
  std::vector<MissingFile> list;
  for (auto& [p, m] : out) list.push_back(m);
  return list;
}

std::map<fs::path, fs::path> searchFolder(const std::vector<fs::path>& missing, const fs::path& folder, size_t maxEntries) {
  std::map<fs::path, fs::path> found;
  if (missing.empty()) return found;
  std::error_code ec;
  // 1. Index the folder tree by lower-case file name, for the names we want.
  std::set<std::string> wanted;
  for (auto& m : missing) wanted.insert(lowerName(m));
  std::map<std::string, std::vector<fs::path>> byName;
  size_t scanned = 0;
  for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec;
       it.increment(ec)) {
    if (++scanned > maxEntries) break;
    if (!it->is_regular_file(ec)) continue;
    const std::string n = lowerName(it->path());
    if (wanted.count(n)) byName[n].push_back(it->path());
  }
  // 2. Pick the best candidate per missing file; same old folder -> same new folder first.
  std::map<fs::path, fs::path> folderMoves;  // old parent -> new parent
  for (auto& m : missing) {
    if (auto mv = folderMoves.find(m.parent_path()); mv != folderMoves.end()) {
      const fs::path guess = mv->second / m.filename();
      if (fs::exists(guess, ec)) { found[m] = guess; continue; }
    }
    auto it = byName.find(lowerName(m));
    if (it == byName.end()) continue;
    const fs::path* best = nullptr;
    int bestScore = -1;
    for (auto& cand : it->second) {
      const int score = sharedParents(m, cand);
      if (score > bestScore) { bestScore = score; best = &cand; }
    }
    found[m] = *best;
    folderMoves.emplace(m.parent_path(), best->parent_path());
  }
  return found;
}

int relinkGraphFiles(const Composition& comp, const std::map<fs::path, fs::path>& map, std::string* error) {
  int changed = 0;
  Composition& c = const_cast<Composition&>(comp);  // read-only walk
  forEachGraph(graphFilesOf(c), [&](const fs::path& file, Graph& g) {
    int here = 0;
    for (auto& n : g.nodes) {
      if (n.file.empty()) continue;
      auto it = map.find(resolveNodeFile(file, n.file));
      if (it == map.end()) continue;
      n.file = relativeNodeFile(file, it->second);
      ++here;
    }
    if (here == 0) return;
    std::string err;
    if (saveGraph(g, file, err)) changed += here;
    else if (error && error->empty()) *error = err;
  });
  return changed;
}

int relinkMedia(Composition& c, const std::map<fs::path, fs::path>& map) {
  int changed = 0;
  auto fix = [&](fs::path& p) {
    if (auto it = map.find(p); it != map.end() && it->second != p) { p = it->second; ++changed; }
  };
  forEachClip(c, [&](Clip& cl) { if (fileBased(cl)) fix(cl.source.path); });
  forEachEffectList(c, [&](std::vector<Effect>& fx) { for (auto& e : fx) fix(e.path); });
  return changed;
}

}  // namespace palantir::core
