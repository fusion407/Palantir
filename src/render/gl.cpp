#include "render/gl.h"

namespace gl {
#define PALANTIR_GL_DEFINE(name, ret, params) ret(PALANTIR_GLAPI* name) params = nullptr;
PALANTIR_GL_FUNCS(PALANTIR_GL_DEFINE)
#undef PALANTIR_GL_DEFINE

bool load(ProcLoader loader, const char** missing) {
#define PALANTIR_GL_LOAD(name, ret, params)                          \
  name = reinterpret_cast<ret(PALANTIR_GLAPI*) params>(loader(#name));     \
  if (!name) {                                                       \
    if (missing) *missing = #name;                                   \
    return false;                                                    \
  }
  PALANTIR_GL_FUNCS(PALANTIR_GL_LOAD)
#undef PALANTIR_GL_LOAD
  return true;
}
}  // namespace gl
