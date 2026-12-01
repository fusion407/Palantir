// GL-free ISF parsing: splits the JSON header from the GLSL body and
// describes the inputs. Used by the engine (to create Params) and by the
// renderer (to build the shader).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace palantir::core {

enum class IsfInputType { Float, Bool, Long, Color, Point2D, Event, Image, Unsupported };

struct IsfInput {
  std::string name, label;
  IsfInputType type = IsfInputType::Unsupported;
  float def[4] = {0, 0, 0, 0};
  float min[4] = {0, 0, 0, 0};
  float max[4] = {1, 1, 1, 1};
};

struct IsfMeta {
  std::string description;
  std::vector<std::string> categories;
  std::vector<IsfInput> inputs;
  std::string body;          // GLSL after the header comment
  bool isEffect = false;     // has an image input named "inputImage"
};

bool parseIsf(const std::filesystem::path& path, IsfMeta& out, std::string& error);

}  // namespace palantir::core
