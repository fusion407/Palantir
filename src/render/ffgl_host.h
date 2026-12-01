// One GL instance of an FFGL 2 effect plugin.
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
  // Renders `inputTex` through the plugin into the currently bound framebuffer `targetFbo`.
  void process(GLuint inputTex, int width, int height, GLuint targetFbo, const std::vector<core::Param>& params,
               const core::ModContext& mod);

 private:
  std::shared_ptr<core::FfglLibrary> lib_;
  ffgl::FFInstanceID inst_ = nullptr;
  int w_ = 0, h_ = 0;
};

}  // namespace palantir::render
