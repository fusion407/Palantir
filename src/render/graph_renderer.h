// GPU side of node graphs (.pgraph): one render target per texture node,
// evaluated in dependency order each frame; Float inputs become uniforms.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>

#include "core/graph.h"
#include "render/gl.h"

namespace palantir::render {

class GraphInstance {
 public:
  GraphInstance() = default;
  GraphInstance(const GraphInstance&) = delete;
  GraphInstance& operator=(const GraphInstance&) = delete;
  ~GraphInstance();

  // Loads a .pgraph file. On failure returns false; the instance keeps its old graph.
  bool load(const std::filesystem::path& file, std::string& error);
  // Uses an in-memory graph (the editor preview).
  bool set(const core::graph::Graph& g, std::string& error);
  const std::filesystem::path& path() const { return path_; }
  const core::graph::Graph& graph() const { return graph_; }
  // True if the file changed on disk since it was loaded.
  bool changedOnDisk() const;
  bool ready() const { return !order_.empty(); }

  // Renders into `outFbo` (w×h, cleared by the caller or not). `input` is the
  // image an effect is applied to (0 for generators). `params` resolves Param nodes by name.
  void render(const core::ModContext& mod, const core::graph::ValueEvaluator::ParamLookup& params, GLuint input,
              GLuint outFbo, int w, int h, GLuint vao);
  // Texture a node produced in the last render (0 if none) — editor previews.
  GLuint nodeTexture(uint64_t node) const;
  const core::graph::ValueEvaluator& values() const { return values_; }
  int width() const { return w_; }
  int height() const { return h_; }
  void releaseTargets();

 private:
  struct Target {
    GLuint fbo[2] = {0, 0}, tex[2] = {0, 0};
    int current = 0;
  };
  core::graph::Graph graph_;
  std::vector<uint64_t> order_;
  core::graph::ValueEvaluator values_;
  std::filesystem::path path_;
  std::filesystem::file_time_type mtime_{};
  std::map<uint64_t, Target> targets_;
  std::map<uint64_t, GLuint> produced_;
  int w_ = 0, h_ = 0;
};

// Frees the node programs (call with the GL context current, at shutdown).
void destroyGraphPrograms();

}  // namespace palantir::render
