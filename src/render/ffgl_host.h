// One GL instance of an FFGL 2 plugin: an effect (one input) or a source (a generator, no input).
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/ffgl_meta.h"
#include "core/model.h"
#include "render/gl.h"

namespace palantir::render {

class FfglInstance {
 public:
  ~FfglInstance();
  bool create(const std::filesystem::path& dll, int width, int height, std::string& error);
  bool isSource() const;
  bool isMixer() const;
  // A mixer: blends `a` (the layers below) and `b` (this layer) into `targetFbo`.
  void processMix(GLuint a, GLuint b, int width, int height, GLuint targetFbo, const std::vector<core::Param>& params,
                  const core::ModContext& mod);
  // Renders into `targetFbo`: `inputTex` through an effect, or a source with inputTex = 0.
  void process(GLuint inputTex, int width, int height, GLuint targetFbo, const std::vector<core::Param>& params,
               const core::ModContext& mod);

 private:
  void run(const GLuint* inputs, unsigned count, int width, int height, GLuint targetFbo, const std::vector<core::Param>& params,
           const core::ModContext& mod);
  std::shared_ptr<core::FfglLibrary> lib_;
  ffgl::FFInstanceID inst_ = nullptr;
  int w_ = 0, h_ = 0;
};

}  // namespace palantir::render
