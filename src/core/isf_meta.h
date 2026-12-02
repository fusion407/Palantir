// GL-free ISF parsing: splits the JSON header from the GLSL body and
// describes the inputs. Used by the engine (to create Params) and by the
// renderer (to build the shader).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace palantir::core {

// Audio: the live input as a texture, one row per channel (L, R): `audio` holds the waveform
// (0.5 = silence), `audioFFT` the spectrum (0..1, low to high). Wired by the renderer.
enum class IsfInputType { Float, Bool, Long, Color, Point2D, Event, Image, Audio, AudioFFT, Unsupported };

struct IsfInput {
  std::string name, label;
  IsfInputType type = IsfInputType::Unsupported;
  float def[4] = {0, 0, 0, 0};
  float min[4] = {0, 0, 0, 0};
  float max[4] = {1, 1, 1, 1};
};

// One render pass. Passes with a TARGET render into a named buffer that later
// passes (and, if persistent, the next frame) can sample; the pass without a
// TARGET (normally the last) is the shader's output.
struct IsfPass {
  std::string target;
  bool persistent = false, floatBuffer = false;
  std::string width, height;  // expressions such as "$WIDTH/2"; empty = output size
};

// Evaluates an ISF size expression: numbers, $WIDTH, $HEIGHT, + - * / ( ),
// floor ceil round abs min max. Returns `fallback` if it cannot be parsed.
double evalIsfExpr(const std::string& expr, double width, double height, double fallback);

struct IsfMeta {
  std::string description;
  std::vector<std::string> categories;
  std::vector<IsfInput> inputs;
  std::string body;          // GLSL after the header comment
  bool isEffect = false;     // has an image input named "inputImage"
  std::vector<IsfPass> passes;  // empty = one pass to the output
};

bool parseIsf(const std::filesystem::path& path, IsfMeta& out, std::string& error);

}  // namespace palantir::core
