cmake_minimum_required(VERSION 3.24)
project(Palantir VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# --- GLFW: windowing, input, GL context -------------------------------------
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG 3.4
  GIT_SHALLOW TRUE)

# --- nlohmann/json: ISF header parsing --------------------------------------
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

FetchContent_MakeAvailable(glfw json)

add_executable(palantir
  src/main.cpp
  src/render/gl.cpp
  src/render/isf.cpp
)
target_include_directories(palantir PRIVATE src)
target_link_libraries(palantir PRIVATE glfw nlohmann_json::nlohmann_json)
if(WIN32)
  target_link_libraries(palantir PRIVATE opengl32)
  target_compile_definitions(palantir PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
if(MSVC)
  target_compile_options(palantir PRIVATE /W4 /permissive- /utf-8)
endif()

# Ship the bundled shaders next to the executable.
add_custom_command(TARGET palantir POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/shaders $<TARGET_FILE_DIR:palantir>/shaders)
