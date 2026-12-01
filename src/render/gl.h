// Minimal OpenGL 4.x core loader. Only the entry points Palantir uses are
// declared; extend the X-macro list in one place when you need more.
#pragma once

#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#ifndef APIENTRY
#define APIENTRY __stdcall
#endif
#else
#ifndef APIENTRY
#define APIENTRY
#endif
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
constexpr GLenum GL_UNSIGNED_BYTE = 0x1401;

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
  X(glDeleteVertexArrays, void, (GLsizei, const GLuint*))

namespace gl {
#define PALANTIR_GL_DECLARE(name, ret, params) extern ret(APIENTRY* name) params;
PALANTIR_GL_FUNCS(PALANTIR_GL_DECLARE)
#undef PALANTIR_GL_DECLARE

using ProcLoader = void* (*)(const char*);
// Returns false and names the first missing function in `missing` on failure.
bool load(ProcLoader loader, const char** missing);
}  // namespace gl
