cmake_minimum_required(VERSION 3.24)
project(Palantir VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
# Some deps (snappy) declare cmake_minimum_required < 3.5, which CMake 4 rejects.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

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

# --- Dear ImGui: control UI (MIT) -------------------------------------------
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.91.9b
  GIT_SHALLOW TRUE)

# --- Snappy: Hap frame compression (BSD-3) ----------------------------------
set(SNAPPY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SNAPPY_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(SNAPPY_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(snappy
  GIT_REPOSITORY https://github.com/google/snappy.git
  GIT_TAG 1.2.1
  GIT_SHALLOW TRUE)

# --- Vidvox Hap reference codec (BSD-2), source only ------------------------
FetchContent_Declare(hap
  GIT_REPOSITORY https://github.com/Vidvox/hap.git
  GIT_TAG master
  GIT_SHALLOW TRUE)

# --- stb (public domain / MIT): stb_dxt for the test-media generator --------
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG master
  GIT_SHALLOW TRUE)

# --- miniaudio: audio capture (public domain / MIT-0), header only ------------
FetchContent_Declare(miniaudio
  GIT_REPOSITORY https://github.com/mackron/miniaudio.git
  GIT_TAG 0.11.21
  GIT_SHALLOW TRUE)

# --- RtMidi: MIDI device I/O (MIT-style) ---------------------------------------
set(RTMIDI_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(RTMIDI_BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(rtmidi
  GIT_REPOSITORY https://github.com/thestk/rtmidi.git
  GIT_TAG 6.0.0
  GIT_SHALLOW TRUE)

# --- Spout2: GPU texture sharing on Windows (Simplified BSD), sources only -------
FetchContent_Declare(spout2
  GIT_REPOSITORY https://github.com/leadedge/Spout2.git
  GIT_TAG 2.007h
  GIT_SHALLOW TRUE)

# --- Ableton Link: tempo/phase sync over the network (GPLv2+; see README "Licence") --
FetchContent_Declare(link
  GIT_REPOSITORY https://github.com/Ableton/link.git
  GIT_TAG Link-3.1.5
  GIT_SHALLOW TRUE
  GIT_SUBMODULES modules/asio-standalone)

FetchContent_MakeAvailable(glfw json snappy rtmidi)
FetchContent_Populate(link)
include(${link_SOURCE_DIR}/AbletonLinkConfig.cmake)
FetchContent_Populate(imgui)
FetchContent_Populate(hap)
FetchContent_Populate(stb)
FetchContent_Populate(miniaudio)
if(WIN32)
  FetchContent_Populate(spout2)
endif()

# --- third-party static libs --------------------------------------------------
add_library(imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/imgui_demo.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC GLFW_INCLUDE_NONE)
target_link_libraries(imgui PUBLIC glfw)

add_library(miniaudio_impl STATIC src/audio/miniaudio_impl.c)
target_include_directories(miniaudio_impl PUBLIC ${miniaudio_SOURCE_DIR})
if(MSVC)
  target_compile_options(miniaudio_impl PRIVATE /w)
endif()

if(WIN32)
  set(SPOUT_DIR ${spout2_SOURCE_DIR}/SPOUTSDK/SpoutGL)
  add_library(spoutgl STATIC
    ${SPOUT_DIR}/Spout.cpp ${SPOUT_DIR}/SpoutCopy.cpp ${SPOUT_DIR}/SpoutDirectX.cpp ${SPOUT_DIR}/SpoutFrameCount.cpp
    ${SPOUT_DIR}/SpoutGL.cpp ${SPOUT_DIR}/SpoutGLextensions.cpp ${SPOUT_DIR}/SpoutReceiver.cpp
    ${SPOUT_DIR}/SpoutSender.cpp ${SPOUT_DIR}/SpoutSenderNames.cpp ${SPOUT_DIR}/SpoutSharedMemory.cpp
    ${SPOUT_DIR}/SpoutUtils.cpp)
  target_include_directories(spoutgl PUBLIC ${SPOUT_DIR})
  target_compile_definitions(spoutgl PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  target_link_libraries(spoutgl PUBLIC opengl32 d3d11 dxgi winmm shlwapi comctl32 version)
  if(MSVC)
    target_compile_options(spoutgl PRIVATE /w)
  endif()
endif()

add_library(hapcodec STATIC ${hap_SOURCE_DIR}/source/hap.c)
target_include_directories(hapcodec PUBLIC ${hap_SOURCE_DIR}/source)
target_link_libraries(hapcodec PUBLIC snappy)
if(MSVC)
  target_compile_options(hapcodec PRIVATE /w)
endif()

# --- Palantir engine (no window/UI dependency) --------------------------------
add_library(palantir_core STATIC
  src/core/model.cpp
  src/core/engine.cpp
  src/core/clock.cpp
  src/core/param.cpp
  src/core/expr.cpp
  src/core/isf_meta.cpp
  src/core/paths.cpp
  src/core/output.cpp
  src/core/midi_clock.cpp
  src/core/ltc.cpp
  src/core/graph.cpp
  src/core/sources.cpp
  src/core/media_relink.cpp
  src/core/library.cpp
  src/control/oscquery.cpp
  src/sys/log.cpp
  src/sys/session.cpp
  src/sys/crash.cpp
  src/control/dmx.cpp
  src/control/artnet.cpp
  src/control/mapping.cpp
  src/control/router.cpp
  src/control/osc.cpp
  src/control/midi_io.cpp
  src/audio/analyzer.cpp
  src/audio/audio_input.cpp
  src/audio/audio_output.cpp
  src/media/mov.cpp
  src/media/hap_player.cpp
  src/media/video_file.cpp
  src/media/recorder.cpp
  src/media/stb_dxt_impl.c
  src/media/stb_image_write_impl.c
  src/media/stb_image_impl.c
  src/media/image.cpp
  src/api/http_server.cpp
  src/api/rest_api.cpp
  src/core/serialize.cpp
  src/core/ffgl_meta.cpp
  src/render/ffgl_host.cpp
  src/video/spout_io.cpp
  src/video/ndi_io.cpp
  src/video/camera_io.cpp
  src/render/gl.cpp
  src/render/isf.cpp
  src/render/compositor.cpp
  src/render/graph_renderer.cpp
  src/render/frame_timer.cpp
  src/sync/link_sync.cpp
  src/ml/model_runner.cpp)
target_include_directories(palantir_core PUBLIC src ${stb_SOURCE_DIR})
if(WIN32)
  target_link_libraries(palantir_core PUBLIC spoutgl)
endif()
target_link_libraries(palantir_core PUBLIC nlohmann_json::nlohmann_json hapcodec miniaudio_impl rtmidi Ableton::Link)
if(WIN32)
  target_link_libraries(palantir_core PUBLIC ws2_32 dnsapi dbghelp mf mfplat mfreadwrite mfuuid ole32 d3d11)
endif()

function(palantir_warnings target)
  if(WIN32)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  endif()
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
  endif()
endfunction()
palantir_warnings(palantir_core)

# --- ML (ONNX Runtime) for the graph's Depth / Segment nodes: on when tools/fetch-ml.ps1 has run --
set(PALANTIR_ML_DIR ${CMAKE_SOURCE_DIR}/deps/ml CACHE PATH "Folder with ONNX Runtime and the models (tools/fetch-ml.ps1)")
option(PALANTIR_WITH_ML "Use ONNX Runtime when it is in PALANTIR_ML_DIR" ON)
if(WIN32 AND PALANTIR_WITH_ML AND EXISTS ${PALANTIR_ML_DIR}/onnxruntime/include/onnxruntime_cxx_api.h)
  set(PALANTIR_ML ON)
  target_include_directories(palantir_core PRIVATE ${PALANTIR_ML_DIR}/onnxruntime/include)
  target_link_libraries(palantir_core PUBLIC ${PALANTIR_ML_DIR}/onnxruntime/lib/onnxruntime.lib)
  target_compile_definitions(palantir_core PRIVATE PALANTIR_HAS_ML=1)
  message(STATUS "Palantir: ML nodes enabled (ONNX Runtime in ${PALANTIR_ML_DIR})")
else()
  set(PALANTIR_ML OFF)
  target_compile_definitions(palantir_core PRIVATE PALANTIR_HAS_ML=0)
  message(STATUS "Palantir: ML nodes disabled (run tools/fetch-ml.ps1 to enable)")
endif()
# --- NDI(R) in/out: on when the NDI SDK headers are found. The runtime is loaded at run time
# from the user's NDI install (NDI_RUNTIME_DIR_V6) and is not copied or shipped. -------------
set(PALANTIR_NDI_SDK "$ENV{NDI_SDK_DIR}" CACHE PATH "NDI SDK folder (contains Include/Processing.NDI.Lib.h)")
if(NOT EXISTS "${PALANTIR_NDI_SDK}/Include/Processing.NDI.Lib.h")
  foreach(cand "C:/Program Files/NDI/NDI 6 SDK" "A:/NDI 6 SDK")
    if(EXISTS "${cand}/Include/Processing.NDI.Lib.h")
      set(PALANTIR_NDI_SDK "${cand}" CACHE PATH "" FORCE)
    endif()
  endforeach()
endif()
option(PALANTIR_WITH_NDI "Build NDI support when the NDI SDK is found" ON)
if(WIN32 AND PALANTIR_WITH_NDI AND EXISTS "${PALANTIR_NDI_SDK}/Include/Processing.NDI.Lib.h")
  target_include_directories(palantir_core PRIVATE "${PALANTIR_NDI_SDK}/Include")
  target_compile_definitions(palantir_core PRIVATE PALANTIR_HAS_NDI=1)
  message(STATUS "Palantir: NDI enabled (SDK in ${PALANTIR_NDI_SDK})")
else()
  target_compile_definitions(palantir_core PRIVATE PALANTIR_HAS_NDI=0)
  message(STATUS "Palantir: NDI disabled (install the NDI SDK or set PALANTIR_NDI_SDK)")
endif()

# Copies the ONNX Runtime DLLs and the models next to a target's executable.
function(palantir_ml_runtime target)
  if(PALANTIR_ML)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${PALANTIR_ML_DIR}/onnxruntime/lib/onnxruntime.dll
              ${PALANTIR_ML_DIR}/onnxruntime/lib/onnxruntime_providers_shared.dll
              $<TARGET_FILE_DIR:${target}>
      COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${target}>/models
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${PALANTIR_ML_DIR}/midas-small.onnx ${PALANTIR_ML_DIR}/u2netp.onnx
              $<TARGET_FILE_DIR:${target}>/models)
  endif()
endfunction()

# --- app ------------------------------------------------------------------------
add_executable(palantir src/main.cpp src/ui/control_panel.cpp src/ui/file_dialog.cpp src/ui/graph_editor.cpp src/ui/theme.cpp)
target_link_libraries(palantir PRIVATE palantir_core imgui glfw)
if(WIN32)
  target_sources(palantir PRIVATE resources/palantir.rc)  # icon and version info
  target_link_libraries(palantir PRIVATE opengl32)
endif()
palantir_warnings(palantir)
palantir_ml_runtime(palantir)

# Ship the bundled shaders next to the executable.
add_custom_command(TARGET palantir POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/shaders $<TARGET_FILE_DIR:palantir>/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/effects $<TARGET_FILE_DIR:palantir>/effects
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/web $<TARGET_FILE_DIR:palantir>/web
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/graphs $<TARGET_FILE_DIR:palantir>/graphs)

# --- tools ----------------------------------------------------------------------
add_executable(hapgen tools/hapgen.cpp)
target_include_directories(hapgen PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(hapgen PRIVATE palantir_core)
palantir_warnings(hapgen)

add_executable(recinfo tools/recinfo.cpp)
target_link_libraries(recinfo PRIVATE palantir_core)
palantir_warnings(recinfo)

add_executable(palantir_mcp tools/palantir_mcp.cpp)
target_link_libraries(palantir_mcp PRIVATE palantir_core)
palantir_warnings(palantir_mcp)

# --- tests ----------------------------------------------------------------------
enable_testing()
add_executable(palantir_tests tests/engine_test.cpp tests/mov_hap_test.cpp tests/modulation_test.cpp tests/control_test.cpp tests/persistence_test.cpp tests/api_test.cpp tests/output_test.cpp tests/pro_test.cpp tests/deck_test.cpp tests/timecode_test.cpp tests/isf_test.cpp tests/player_test.cpp tests/graph_test.cpp tests/image_test.cpp tests/sync_test.cpp tests/ml_test.cpp tests/ndi_test.cpp tests/camera_test.cpp tests/artnet_test.cpp tests/media_test.cpp tests/transport_test.cpp tests/control_api_test.cpp tests/robustness_test.cpp tests/audio_test.cpp tests/polish_test.cpp tests/mixer_test.cpp tests/video_file_test.cpp tests/library_test.cpp
  tests/test_main.cpp)
target_include_directories(palantir_tests PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(palantir_tests PRIVATE palantir_core)
target_compile_definitions(palantir_tests PRIVATE PALANTIR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
palantir_warnings(palantir_tests)
palantir_ml_runtime(palantir_tests)
add_test(NAME palantir_tests COMMAND palantir_tests)

# --- FFGL test plugin (Windows): built into <exe dir>/plugins -----------------------
if(WIN32)
  add_library(palantir_test_invert SHARED tests/ffgl_test_plugin.cpp src/render/gl.cpp)
  target_include_directories(palantir_test_invert PRIVATE src)
  target_link_libraries(palantir_test_invert PRIVATE opengl32)
  set_target_properties(palantir_test_invert PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/Debug/plugins
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Release/plugins)
  palantir_warnings(palantir_test_invert)
  add_dependencies(palantir_tests palantir_test_invert)
  target_compile_definitions(palantir_tests PRIVATE PALANTIR_TEST_PLUGIN="$<TARGET_FILE:palantir_test_invert>")
  # A source (generator) plugin with predictable output, for the FFGL source host.
  add_library(palantir_test_gradient SHARED tests/ffgl_test_source.cpp src/render/gl.cpp)
  target_include_directories(palantir_test_gradient PRIVATE src)
  target_link_libraries(palantir_test_gradient PRIVATE opengl32)
  set_target_properties(palantir_test_gradient PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/Debug/plugins
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Release/plugins)
  palantir_warnings(palantir_test_gradient)
  add_dependencies(palantir_tests palantir_test_gradient)
  # A mixer plugin (two inputs), used as a layer blend mode.
  add_library(palantir_test_mixer SHARED tests/ffgl_test_mixer.cpp src/render/gl.cpp)
  target_include_directories(palantir_test_mixer PRIVATE src)
  target_link_libraries(palantir_test_mixer PRIVATE opengl32)
  set_target_properties(palantir_test_mixer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/Debug/plugins
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Release/plugins)
  palantir_warnings(palantir_test_mixer)
  add_dependencies(palantir_tests palantir_test_mixer)
  target_compile_definitions(palantir_tests PRIVATE PALANTIR_TEST_MIXER="$<TARGET_FILE:palantir_test_mixer>")
  add_dependencies(palantir palantir_test_gradient palantir_test_invert palantir_test_mixer)
  target_compile_definitions(palantir_tests PRIVATE PALANTIR_TEST_SOURCE="$<TARGET_FILE:palantir_test_gradient>")
endif()
