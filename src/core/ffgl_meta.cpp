#include "core/ffgl_meta.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#endif

namespace palantir::core {

using namespace palantir::ffgl;

namespace {

std::string readName(const void* p, size_t max) {
  if (!p) return {};
  const char* s = static_cast<const char*>(p);
  size_t n = 0;
  while (n < max && s[n] != 0) ++n;
  return std::string(s, n);
}

bool isPointerFail(const FFMixed& m) {
  return m.PointerValue == nullptr || m.UIntValue == FF_FAIL;
}

}  // namespace

FfglLibrary::~FfglLibrary() {
  if (main_) main_(FF_DEINITIALISE, mixedU(0), nullptr);
#ifdef _WIN32
  if (module_) FreeLibrary(static_cast<HMODULE>(module_));
#endif
}

std::shared_ptr<FfglLibrary> FfglLibrary::load(const std::filesystem::path& dll, std::string& error) {
  static std::mutex m;
  static std::map<std::filesystem::path, std::weak_ptr<FfglLibrary>> cache;
  std::lock_guard lk(m);
  const auto key = std::filesystem::absolute(dll).lexically_normal();
  if (auto it = cache.find(key); it != cache.end())
    if (auto sp = it->second.lock()) return sp;

#ifdef _WIN32
  auto lib = std::shared_ptr<FfglLibrary>(new FfglLibrary());
  lib->module_ = LoadLibraryW(key.wstring().c_str());
  if (!lib->module_) { error = "cannot load DLL (error " + std::to_string(GetLastError()) + ")"; return nullptr; }
  lib->main_ = reinterpret_cast<PlugMain>(GetProcAddress(static_cast<HMODULE>(lib->module_), "plugMain"));
  if (!lib->main_) { error = "not an FFGL plugin (no plugMain)"; return nullptr; }

  const FFMixed infoPtr = lib->main_(FF_GET_INFO, mixedU(0), nullptr);
  if (isPointerFail(infoPtr)) { error = "plugin returned no info"; return nullptr; }
  const auto* info = static_cast<const PluginInfoStruct*>(infoPtr.PointerValue);
  FfglInfo& fi = lib->info_;
  fi.name = readName(info->PluginName, sizeof info->PluginName);
  fi.type = info->PluginType;
  fi.apiMajor = info->APIMajorVersion;
  fi.apiMinor = info->APIMinorVersion;
  if (fi.apiMajor < 2) { error = "FFGL " + std::to_string(fi.apiMajor) + ".x plugin: only FFGL 2 is supported"; return nullptr; }
  if (lib->main_(FF_INITIALISE_V2, mixedU(0), nullptr).UIntValue != FF_SUCCESS) { error = "plugin failed to initialise"; return nullptr; }

  const FFUInt32 n = lib->main_(FF_GET_NUM_PARAMETERS, mixedU(0), nullptr).UIntValue;
  for (FFUInt32 i = 0; i < n && n != FF_FAIL && i < 256; ++i) {
    FfglParamInfo p;
    p.name = readName(lib->main_(FF_GET_PARAMETER_NAME, mixedU(i), nullptr).PointerValue, 64);
    if (p.name.empty()) p.name = "param " + std::to_string(i + 1);
    p.type = lib->main_(FF_GET_PARAMETER_TYPE, mixedU(i), nullptr).UIntValue;
    const FFUInt32 defBits = lib->main_(FF_GET_PARAMETER_DEFAULT, mixedU(i), nullptr).UIntValue;
    std::memcpy(&p.def, &defBits, sizeof p.def);
    GetRangeStruct range{i, {0.f, 1.f}};
    if (lib->main_(FF_GET_RANGE, mixedP(&range), nullptr).UIntValue == FF_SUCCESS && range.range.max != range.range.min) {
      p.min = range.range.min;
      p.max = range.range.max;
    }
    p.supported = p.type != FF_TYPE_TEXT && p.type != FF_TYPE_FILE && p.type != FF_TYPE_BUFFER;
    fi.params.push_back(p);
  }
  cache[key] = lib;
  return lib;
#else
  (void)dll;
  error = "FFGL hosting is only implemented on Windows";
  return nullptr;
#endif
}

bool queryFfgl(const std::filesystem::path& dll, FfglInfo& out, std::string& error) {
  auto lib = FfglLibrary::load(dll, error);
  if (!lib) return false;
  out = lib->info();
  return true;
}

std::vector<Param> paramsFromFfgl(const FfglInfo& info, Composition& c) {
  std::vector<Param> out;
  for (auto& fp : info.params) {
    if (!fp.supported) continue;
    Param p;
    p.id = c.newId();
    p.name = fp.name;
    p.label = fp.name;
    p.min = fp.min;
    p.max = fp.max;
    switch (fp.type) {
      case FF_TYPE_BOOLEAN:
      case FF_TYPE_EVENT: p.type = ParamType::Bool; p.min = 0; p.max = 1; break;
      case FF_TYPE_INTEGER:
      case FF_TYPE_OPTION: p.type = ParamType::Int; break;
      default: p.type = ParamType::Float; break;
    }
    p.value[0] = p.def[0] = std::clamp(fp.def, std::min(p.min, p.max), std::max(p.min, p.max));
    p.phase.from = p.min;
    p.phase.to = p.max;
    out.push_back(std::move(p));
  }
  return out;
}

}  // namespace palantir::core
