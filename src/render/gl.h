// Minimal OpenGL 4.x core loader. Only the entry points Palantir uses are
// declared; extend the X-macro list in one place when you need more.
#pragma once

#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#define PALANTIR_GLAPI __stdcall
#else
#define PALANTIR_GLAPI
#endif

using GLenum = unsigned int;
using GLbitfield = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLfloat = float;
using GLchar = char;
using GLubyte = unsigned char;
using GLuint64 = std::uint64_t;
using GLsync = struct __GLsync*;

constexpr GLenum GL_FALSE_ = 0;
constexpr GLenum GL_TRIANGLES = 0x0004;
constexpr GLenum GL_COLOR_BUFFER_BIT = 0x00004000;
constexpr GLenum GL_FRAGMENT_SHADER = 0x8B30;
constexpr GLenum GL_VERTEX_SHADER = 0x8B31;
constexpr GLenum GL_COMPILE_STATUS = 0x8B81;
constexpr GLenum GL_LINK_STATUS = 0x8B82;
constexpr GLenum GL_INFO_LOG_LENGTH = 0x8B84;
constexpr GLenum GL_VERSION = 0x1F02;
constexpr GLenum GL_RENDERER = 0x1F01;
constexpr GLenum GL_RGB = 0x1907;
constexpr GLenum GL_RGBA = 0x1908;
constexpr GLenum GL_RGBA8 = 0x8058;
constexpr GLenum GL_UNSIGNED_BYTE = 0x1401;
constexpr GLenum GL_TEXTURE_2D = 0x0DE1;
constexpr GLenum GL_TEXTURE0 = 0x84C0;
constexpr GLenum GL_TEXTURE_MIN_FILTER = 0x2801;
constexpr GLenum GL_TEXTURE_MAG_FILTER = 0x2800;
constexpr GLenum GL_TEXTURE_WRAP_S = 0x2802;
constexpr GLenum GL_TEXTURE_WRAP_T = 0x2803;
constexpr GLenum GL_LINEAR = 0x2601;
constexpr GLenum GL_CLAMP_TO_EDGE = 0x812F;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40;
constexpr GLenum GL_COLOR_ATTACHMENT0 = 0x8CE0;
constexpr GLenum GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum GL_UNPACK_ALIGNMENT = 0x0CF5;
constexpr GLenum GL_PACK_ALIGNMENT = 0x0D05;
constexpr GLenum GL_BLEND = 0x0BE2;
constexpr GLenum GL_SCISSOR_TEST = 0x0C11;
constexpr GLenum GL_ARRAY_BUFFER = 0x8892;
constexpr GLenum GL_DYNAMIC_DRAW = 0x88E8;
constexpr GLenum GL_FLOAT = 0x1406;
constexpr GLenum GL_ONE = 1;
constexpr GLenum GL_BGRA = 0x80E1;
constexpr GLenum GL_TEXTURE_SWIZZLE_A = 0x8E45;
constexpr GLenum GL_RGBA32F = 0x8814;
constexpr GLenum GL_R32F = 0x822E;
constexpr GLenum GL_PIXEL_PACK_BUFFER = 0x88EB;
constexpr GLenum GL_STREAM_READ = 0x88E1;
constexpr GLbitfield GL_MAP_READ_BIT = 0x0001;
constexpr GLenum GL_SYNC_GPU_COMMANDS_COMPLETE = 0x9117;
constexpr GLenum GL_ALREADY_SIGNALED = 0x911A;
constexpr GLenum GL_CONDITION_SATISFIED = 0x911C;
constexpr GLenum GL_READ_FRAMEBUFFER = 0x8CA8;
constexpr GLenum GL_DRAW_FRAMEBUFFER = 0x8CA9;
constexpr GLenum GL_NEAREST = 0x2600;
constexpr GLenum GL_TIMESTAMP = 0x8E28;
constexpr GLenum GL_QUERY_RESULT = 0x8866;
constexpr GLenum GL_QUERY_RESULT_AVAILABLE = 0x8867;
constexpr GLenum GL_RED = 0x1903;
constexpr GLenum GL_R8 = 0x8229;
constexpr GLenum GL_RG = 0x8227;
constexpr GLenum GL_RG8 = 0x822B;

// name, return type, params
#define PALANTIR_GL_FUNCS(X)                                                        \
  X(glViewport, void, (GLint, GLint, GLsizei, GLsizei))                            \
  X(glClearColor, void, (GLfloat, GLfloat, GLfloat, GLfloat))                      \
  X(glClear, void, (GLbitfield))                                                   \
  X(glDrawArrays, void, (GLenum, GLint, GLsizei))                                  \
  X(glReadPixels, void, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))   \
  X(glFinish, void, ())                                                            \
  X(glGetString, const GLubyte*, (GLenum))                                         \
  X(glCreateShader, GLuint, (GLenum))                                              \
  X(glShaderSource, void, (GLuint, GLsizei, const GLchar* const*, const GLint*))   \
  X(glCompileShader, void, (GLuint))                                               \
  X(glGetShaderiv, void, (GLuint, GLenum, GLint*))                                 \
  X(glGetShaderInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                \
  X(glDeleteShader, void, (GLuint))                                                \
  X(glCreateProgram, GLuint, ())                                                   \
  X(glAttachShader, void, (GLuint, GLuint))                                        \
  X(glLinkProgram, void, (GLuint))                                                 \
  X(glGetProgramiv, void, (GLuint, GLenum, GLint*))                                \
  X(glGetProgramInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))               \
  X(glDeleteProgram, void, (GLuint))                                               \
  X(glUseProgram, void, (GLuint))                                                  \
  X(glGetUniformLocation, GLint, (GLuint, const GLchar*))                          \
  X(glUniform1f, void, (GLint, GLfloat))                                           \
  X(glUniform1i, void, (GLint, GLint))                                             \
  X(glUniform2f, void, (GLint, GLfloat, GLfloat))                                  \
  X(glUniform4f, void, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                \
  X(glGenVertexArrays, void, (GLsizei, GLuint*))                                   \
  X(glBindVertexArray, void, (GLuint))                                             \
  X(glDeleteVertexArrays, void, (GLsizei, const GLuint*))                          \
  X(glEnable, void, (GLenum))                                                      \
  X(glDisable, void, (GLenum))                                                     \
  X(glPixelStorei, void, (GLenum, GLint))                                          \
  X(glGenTextures, void, (GLsizei, GLuint*))                                       \
  X(glDeleteTextures, void, (GLsizei, const GLuint*))                              \
  X(glBindTexture, void, (GLenum, GLuint))                                         \
  X(glActiveTexture, void, (GLenum))                                               \
  X(glTexParameteri, void, (GLenum, GLenum, GLint))                                \
  X(glTexImage2D, void, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
  X(glTexSubImage2D, void, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
  X(glCompressedTexImage2D, void, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*)) \
  X(glCompressedTexSubImage2D, void, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void*)) \
  X(glGenFramebuffers, void, (GLsizei, GLuint*))                                   \
  X(glDeleteFramebuffers, void, (GLsizei, const GLuint*))                          \
  X(glBindFramebuffer, void, (GLenum, GLuint))                                     \
  X(glFramebufferTexture2D, void, (GLenum, GLenum, GLenum, GLuint, GLint))         \
  X(glCheckFramebufferStatus, GLenum, (GLenum))                                   \
  X(glGenBuffers, void, (GLsizei, GLuint*))                                        \
  X(glDeleteBuffers, void, (GLsizei, const GLuint*))                               \
  X(glBindBuffer, void, (GLenum, GLuint))                                          \
  X(glBufferData, void, (GLenum, std::ptrdiff_t, const void*, GLenum))             \
  X(glVertexAttribPointer, void, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
  X(glEnableVertexAttribArray, void, (GLuint))                                     \
  X(glBlendFunc, void, (GLenum, GLenum))                                           \
  X(glUniform2fv, void, (GLint, GLsizei, const GLfloat*))                          \
  X(glGetIntegerv, void, (GLenum, GLint*))                                         \
  X(glMapBufferRange, void*, (GLenum, std::ptrdiff_t, std::ptrdiff_t, GLbitfield)) \
  X(glUnmapBuffer, GLboolean, (GLenum))                                            \
  X(glFenceSync, GLsync, (GLenum, GLbitfield))                                     \
  X(glClientWaitSync, GLenum, (GLsync, GLbitfield, GLuint64))                      \
  X(glDeleteSync, void, (GLsync))                                                  \
  X(glBlitFramebuffer, void, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
  X(glGenQueries, void, (GLsizei, GLuint*))                                        \
  X(glDeleteQueries, void, (GLsizei, const GLuint*))                               \
  X(glQueryCounter, void, (GLuint, GLenum))                                        \
  X(glGetQueryObjectiv, void, (GLuint, GLenum, GLint*))                            \
  X(glGetQueryObjectui64v, void, (GLuint, GLenum, GLuint64*))

namespace gl {
#define PALANTIR_GL_DECLARE(name, ret, params) extern ret(PALANTIR_GLAPI* name) params;
PALANTIR_GL_FUNCS(PALANTIR_GL_DECLARE)
#undef PALANTIR_GL_DECLARE

using ProcLoader = void* (*)(const char*);
// Returns false and names the first missing function in `missing` on failure.
bool load(ProcLoader loader, const char** missing);
}  // namespace gl
