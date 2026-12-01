// GPU side of node graphs (.pgraph): one render target per texture node,
// evaluated in dependency order each frame; Float inputs become uniforms.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/graph.h"
#include "render/gl.h"

namespace palantir::render {

class GraphInstance {
 public:
  GraphInstance();
  GraphInstance(const GraphInstance&) = delete;
  GraphInstance& operator=(const GraphInstance&) = delete;
  ~GraphInstance();

  // Loads a .pgraph file. On failure returns false; the instance keeps its old graph.
  bool load(const std::filesystem::path& file, std::string& error);
  // Uses an in-memory graph (the editor preview). Relative node files resolve against baseFile().
  bool set(const core::graph::Graph& g, std::string& error);
  // The graph file that Image / Sub-graph node paths are relative to (load() sets it).
  void setBaseFile(const std::filesystem::path& f) { base_ = f; }
  const std::filesystem::path& baseFile() const { return base_; }
  const std::filesystem::path& path() const { return path_; }
  const core::graph::Graph& graph() const { return graph_; }
  // True if the file, or an image or sub-graph it uses, changed on disk since it was loaded.
  bool changedOnDisk() const;
  bool dependenciesChanged() const;  // images and sub-graphs only
  void reloadDependencies();         // drop images and sub-graphs; they reload on the next render
  // Why an Image / Sub-graph node shows nothing ("" if fine).
  std::string nodeError(uint64_t node) const;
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
  struct Picture {
    std::filesystem::path file;
    std::filesystem::file_time_type mtime{};
    GLuint tex = 0;
    int w = 0, h = 0;
  };
  void releasePictures();
  GLuint picture(const core::graph::Node& n, int& w, int& h);
  void renderSubgraph(const core::graph::Node& n, const core::ModContext& mod, GLuint fbo, int w, int h, GLuint vao);
  // Depth / Segment: feeds the model and returns the latest map texture (0 until there is one).
  GLuint mlMap(const core::graph::Node& n, GLuint input, GLuint vao);
  struct MlState;
  void releaseMl();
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
  std::filesystem::path base_;
  std::map<uint64_t, Picture> pictures_;
  std::map<uint64_t, std::unique_ptr<GraphInstance>> subs_;
  std::map<uint64_t, std::unique_ptr<MlState>> ml_;
  std::map<uint64_t, std::string> nodeErrors_;
  std::vector<std::filesystem::path> ancestors_;  // graph files that include this one (loop guard)
};

// Frees the node programs (call with the GL context current, at shutdown).
void destroyGraphPrograms();

}  // namespace palantir::render
