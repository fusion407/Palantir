// FFGL plugin loading and metadata (GL-free). A Library keeps the DLL loaded
// and calls FF_INITIALISE_V2 once; the renderer creates GL instances from it.
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/ffgl_abi.h"
#include "core/model.h"

namespace palantir::core {

struct FfglParamInfo {
  std::string name;
  ffgl::FFUInt32 type = 0;
  float def = 0, min = 0, max = 1;
  bool supported = true;  // text/file/buffer params are not exposed
};

struct FfglInfo {
  std::string name;
  ffgl::FFUInt32 type = ffgl::FF_EFFECT;
  unsigned apiMajor = 0, apiMinor = 0;
  std::vector<FfglParamInfo> params;
};

// A loaded plugin DLL (shared by all instances of it).
class FfglLibrary {
 public:
  ~FfglLibrary();
  static std::shared_ptr<FfglLibrary> load(const std::filesystem::path& dll, std::string& error);
  const FfglInfo& info() const { return info_; }
  ffgl::FFMixed call(ffgl::FFUInt32 code, ffgl::FFMixed in, ffgl::FFInstanceID inst = nullptr) const {
    return main_(code, in, inst);
  }

 private:
  void* module_ = nullptr;
  ffgl::PlugMain main_ = nullptr;
  FfglInfo info_;
};

// Loads (cached per path) and reads metadata.
bool queryFfgl(const std::filesystem::path& dll, FfglInfo& out, std::string& error);
// Params for the plugin's supported parameters (named like the plugin's), ids from `c`.
std::vector<Param> paramsFromFfgl(const FfglInfo& info, Composition& c);

}  // namespace palantir::core
