#include "render/ffgl_host.h"

#include <cmath>
#include <cstring>

namespace palantir::render {

using namespace palantir::ffgl;

namespace {
constexpr GLenum kDepthTest = 0x0B71, kCullFace = 0x0B44;
}

FfglInstance::~FfglInstance() {
  if (lib_ && inst_) lib_->call(FF_DEINSTANTIATE_GL, mixedU(0), inst_);
}

bool FfglInstance::create(const std::filesystem::path& dll, int width, int height, std::string& error) {
  lib_ = core::FfglLibrary::load(dll, error);
  if (!lib_) return false;
  if (lib_->info().type != FF_EFFECT && lib_->info().type != FF_SOURCE && lib_->info().type != FF_MIXER) {
    error = "unknown FFGL plugin type";
    return false;
  }
  static const SetHostinfoStruct host{"Palantir", "0.4"};
  lib_->call(FF_SET_HOSTINFO, mixedP(const_cast<SetHostinfoStruct*>(&host)));
  FFGLViewportStruct vp{0, 0, static_cast<unsigned>(width), static_cast<unsigned>(height)};
  const FFMixed r = lib_->call(FF_INSTANTIATE_GL, mixedP(&vp));
  if (r.PointerValue == nullptr || r.UIntValue == FF_FAIL) { error = "plugin failed to create a GL instance"; return false; }
  inst_ = r.PointerValue;
  w_ = width;
  h_ = height;
  return true;
}

bool FfglInstance::isSource() const { return lib_ && lib_->info().type == FF_SOURCE; }
bool FfglInstance::isMixer() const { return lib_ && lib_->info().type == FF_MIXER; }

void FfglInstance::process(GLuint inputTex, int width, int height, GLuint targetFbo,
                           const std::vector<core::Param>& params, const core::ModContext& mod) {
  run(&inputTex, inputTex ? 1u : 0u, width, height, targetFbo, params, mod);  // a source gets no inputs
}

void FfglInstance::processMix(GLuint a, GLuint b, int width, int height, GLuint targetFbo,
                              const std::vector<core::Param>& params, const core::ModContext& mod) {
  const GLuint inputs[2] = {a, b};
  run(inputs, 2, width, height, targetFbo, params, mod);
}

void FfglInstance::run(const GLuint* inputTexs, unsigned count, int width, int height, GLuint targetFbo,
                       const std::vector<core::Param>& params, const core::ModContext& mod) {
  if (!inst_) return;
  if (width != w_ || height != h_) {
    FFGLViewportStruct vp{0, 0, static_cast<unsigned>(width), static_cast<unsigned>(height)};
    lib_->call(FF_RESIZE, mixedP(&vp), inst_);
    w_ = width;
    h_ = height;
  }
  double t = mod.time;
  lib_->call(FF_SET_TIME, mixedP(&t), inst_);
  SetBeatinfoStruct beat{static_cast<float>(mod.bpm), static_cast<float>(std::fmod(mod.beats, 4.0) / 4.0)};
  lib_->call(FF_SET_BEATINFO, mixedP(&beat), inst_);

  // Parameters are matched to the plugin's by name (the order may change between plugin versions).
  const auto& info = lib_->info().params;
  for (const auto& p : params) {
    for (FFUInt32 i = 0; i < info.size(); ++i) {
      if (info[i].name != p.name) continue;
      const float v = core::evaluate1(p, mod);
      SetParameterStruct sp{i, mixedU(0)};
      std::memcpy(&sp.NewParameterValue.UIntValue, &v, sizeof v);
      lib_->call(FF_SET_PARAMETER, mixedP(&sp), inst_);
      break;
    }
  }

  FFGLTextureStruct tex[2];
  FFGLTextureStruct* inputs[2] = {&tex[0], &tex[1]};
  for (unsigned i = 0; i < count && i < 2; ++i)
    tex[i] = {static_cast<FFUInt32>(width), static_cast<FFUInt32>(height), static_cast<FFUInt32>(width), static_cast<FFUInt32>(height), inputTexs[i]};
  ProcessOpenGLStruct pgl{count, count ? inputs : nullptr, targetFbo};
  gl::glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
  gl::glViewport(0, 0, width, height);
  gl::glActiveTexture(GL_TEXTURE0);
  lib_->call(FF_PROCESS_OPENGL, mixedP(&pgl), inst_);

  // Plugins may leave state behind; reset what the compositor relies on.
  gl::glUseProgram(0);
  gl::glBindVertexArray(0);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glDisable(GL_BLEND);
  gl::glDisable(kDepthTest);
  gl::glDisable(kCullFace);
  gl::glDisable(GL_SCISSOR_TEST);
}

}  // namespace palantir::render
