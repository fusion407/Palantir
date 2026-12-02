// Minimal FFGL 2 mixer used to test Palantir's plugin host: crossfades its two inputs
// (input 0 = the layers below, input 1 = the layer) by "Balance" (0 = input 0, 1 = input 1).
// Built as plugins/palantir_test_mixer.dll.
#include <windows.h>

#include <cstring>

#include "core/ffgl_abi.h"
#include "render/gl.h"

using namespace palantir::ffgl;

namespace {

PluginInfoStruct g_info = {2, 1, {'P', 'T', 'M', 'X'}, "Test Mixer", FF_MIXER};
bool g_glLoaded = false;

struct Instance {
  GLuint prog = 0, vao = 0;
  GLint locA = -1, locB = -1, locAmount = -1;
  float amount = 0.5f;
};

void* loadGl(const char* name) {
  void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
  if (!p || p == reinterpret_cast<void*>(1) || p == reinterpret_cast<void*>(2) || p == reinterpret_cast<void*>(-1)) {
    static HMODULE gl = LoadLibraryA("opengl32.dll");
    p = reinterpret_cast<void*>(GetProcAddress(gl, name));
  }
  return p;
}

GLuint stage(GLenum type, const char* src) {
  GLuint s = gl::glCreateShader(type);
  gl::glShaderSource(s, 1, &src, nullptr);
  gl::glCompileShader(s);
  return s;
}

Instance* instantiate() {
  if (!g_glLoaded) {
    if (!gl::load(&loadGl, nullptr)) return nullptr;
    g_glLoaded = true;
  }
  auto* inst = new Instance();
  const GLuint vs = stage(GL_VERTEX_SHADER, R"(#version 410 core
out vec2 uv;
void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); })");
  const GLuint fs = stage(GL_FRAGMENT_SHADER, R"(#version 410 core
in vec2 uv; out vec4 color; uniform sampler2D a; uniform sampler2D b; uniform float amount;
void main() { vec4 x = texture(a, uv), y = texture(b, uv); color = vec4(mix(x.rgb, y.rgb, amount), max(x.a, y.a)); })");
  inst->prog = gl::glCreateProgram();
  gl::glAttachShader(inst->prog, vs);
  gl::glAttachShader(inst->prog, fs);
  gl::glLinkProgram(inst->prog);
  gl::glDeleteShader(vs);
  gl::glDeleteShader(fs);
  inst->locA = gl::glGetUniformLocation(inst->prog, "a");
  inst->locB = gl::glGetUniformLocation(inst->prog, "b");
  inst->locAmount = gl::glGetUniformLocation(inst->prog, "amount");
  gl::glGenVertexArrays(1, &inst->vao);
  return inst;
}

FFMixed fail() { return mixedU(FF_FAIL); }

}  // namespace

extern "C" __declspec(dllexport) FFMixed __stdcall plugMain(FFUInt32 code, FFMixed in, FFInstanceID id) {
  auto* inst = static_cast<Instance*>(id);
  switch (code) {
    case FF_GET_INFO: return mixedP(&g_info);
    case FF_INITIALISE_V2:
    case FF_DEINITIALISE:
    case FF_SET_TIME:
    case FF_SET_BEATINFO:
    case FF_SET_HOSTINFO:
    case FF_RESIZE: return mixedU(FF_SUCCESS);
    case FF_GET_NUM_PARAMETERS: return mixedU(1);
    case FF_GET_PARAMETER_NAME: return in.UIntValue == 0 ? mixedP(const_cast<char*>("Balance")) : fail();
    case FF_GET_PARAMETER_TYPE: return in.UIntValue == 0 ? mixedU(FF_TYPE_STANDARD) : fail();
    case FF_GET_PARAMETER_DEFAULT: {
      if (in.UIntValue != 0) return fail();
      const float def = 0.5f;
      FFUInt32 bits;
      std::memcpy(&bits, &def, 4);
      return mixedU(bits);
    }
    case FF_GET_RANGE: {
      auto* r = static_cast<GetRangeStruct*>(in.PointerValue);
      if (!r || r->parameterNumber != 0) return fail();
      r->range = {0.f, 1.f};
      return mixedU(FF_SUCCESS);
    }
    case FF_GET_PLUGIN_CAPS:
      if (in.UIntValue == FF_CAP_MINIMUM_INPUT_FRAMES || in.UIntValue == FF_CAP_MAXIMUM_INPUT_FRAMES) return mixedU(2);
      return mixedU(0);
    case FF_INSTANTIATE_GL: {
      Instance* created = instantiate();
      return created ? mixedP(created) : fail();
    }
    case FF_DEINSTANTIATE_GL:
      if (!inst) return fail();
      gl::glDeleteProgram(inst->prog);
      gl::glDeleteVertexArrays(1, &inst->vao);
      delete inst;
      return mixedU(FF_SUCCESS);
    case FF_SET_PARAMETER: {
      auto* sp = static_cast<SetParameterStruct*>(in.PointerValue);
      if (!inst || !sp || sp->ParameterNumber != 0) return fail();
      std::memcpy(&inst->amount, &sp->NewParameterValue.UIntValue, 4);
      return mixedU(FF_SUCCESS);
    }
    case FF_PROCESS_OPENGL: {
      auto* pgl = static_cast<ProcessOpenGLStruct*>(in.PointerValue);
      if (!inst || !pgl || pgl->numInputTextures < 2 || !pgl->inputTextures[0] || !pgl->inputTextures[1]) return fail();
      gl::glUseProgram(inst->prog);
      gl::glActiveTexture(GL_TEXTURE0);
      gl::glBindTexture(GL_TEXTURE_2D, pgl->inputTextures[0]->Handle);
      gl::glActiveTexture(GL_TEXTURE0 + 1);
      gl::glBindTexture(GL_TEXTURE_2D, pgl->inputTextures[1]->Handle);
      gl::glActiveTexture(GL_TEXTURE0);
      gl::glUniform1i(inst->locA, 0);
      gl::glUniform1i(inst->locB, 1);
      gl::glUniform1f(inst->locAmount, inst->amount);
      gl::glBindVertexArray(inst->vao);
      gl::glDrawArrays(GL_TRIANGLES, 0, 3);
      return mixedU(FF_SUCCESS);
    }
    default: return fail();
  }
}
