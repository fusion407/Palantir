// Compositor: turns the Composition into textures each frame.
//
//   per layer (bottom → top): active clip → scratch RT → blend into comp (ping-pong)
//   comp × master opacity → final RT   (shown in the preview and every output)
//
// Owns per-clip GPU resources (ISF programs, Hap players + textures, thumbnails)
// keyed by clip id; resources for clips that left the grid are released.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/model.h"
#include "media/hap_player.h"
#include "render/gl.h"
#include "render/isf.h"

namespace palantir::render {

struct RenderTarget {
  GLuint fbo = 0, tex = 0;
  int w = 0, h = 0;
  bool create(int width, int height);
  void destroy();
};

class Compositor {
 public:
  bool init(std::string& error);
  void shutdown();

  // Renders the whole composition at engine time `now` into finalTexture().
  void render(const core::Composition& comp, double now);
  GLuint finalTexture() const { return final_.tex; }
  int width() const { return final_.w; }
  int height() const { return final_.h; }

  // Thumbnail for a clip, or 0 if not ready yet. Renders lazily.
  GLuint thumbnail(const core::Clip& clip);
  // Last load error for a clip (empty when fine).
  std::string clipError(uint64_t clipId) const;

  // Drops resources for clips no longer in `comp`. Call when the model changes.
  void collect(const core::Composition& comp);

  // Draws `tex` to the currently bound framebuffer as a fullscreen triangle.
  // `vao` must belong to the current context (VAOs are not shared).
  void drawTexture(GLuint tex, GLuint vao, int viewportW, int viewportH, bool fit, int srcW, int srcH);
  bool readFinalPixels(std::vector<unsigned char>& rgb);

 private:
  struct ClipRes {
    std::unique_ptr<isf::Shader> isf;
    std::unique_ptr<media::HapPlayer> hap;
    GLuint hapTex = 0;
    int texW = 0, texH = 0;  // padded to multiples of 4
    bool hasFrame = false;
    std::vector<uint8_t> dxt;
    RenderTarget thumb;
    bool thumbDone = false;
    std::string error;
    bool failed = false;
  };

  ClipRes& resFor(const core::Clip& clip);
  // Renders clip into `target`; returns false if nothing was drawn.
  bool renderClip(const core::Clip& clip, ClipRes& r, double clipTime, const RenderTarget& target);
  void pumpMovie(ClipRes& r, size_t frame);

  std::map<uint64_t, ClipRes> res_;
  RenderTarget compA_, compB_, scratch_, final_;
  GLuint vao_ = 0;
  GLuint movieProg_ = 0, blendProg_ = 0, masterProg_ = 0, blitProg_ = 0;
  int frameIndex_ = 0;
  double lastNow_ = 0;
};

}  // namespace palantir::render
