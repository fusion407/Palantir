// Subset of the FreeFrame GL 2 plugin ABI needed by a host. Constants and
// struct layouts follow the FFGL SDK's FFGL.h (Copyright (c) 2018
// www.freeframe.org, BSD-style licence; https://github.com/resolume/ffgl).
#pragma once

#include <cstdint>

namespace palantir::ffgl {

using FFUInt32 = uint32_t;

union FFMixed {
  FFUInt32 UIntValue;
  void* PointerValue;
};
using FFInstanceID = void*;

#ifdef _WIN32
using PlugMain = FFMixed(__stdcall*)(FFUInt32 functionCode, FFMixed inputValue, FFInstanceID instanceID);
#else
using PlugMain = FFMixed (*)(FFUInt32 functionCode, FFMixed inputValue, FFInstanceID instanceID);
#endif

constexpr FFUInt32 FF_SUCCESS = 0, FF_FAIL = 0xFFFFFFFF;

// Function codes.
constexpr FFUInt32 FF_GET_INFO = 0, FF_DEINITIALISE = 2, FF_GET_NUM_PARAMETERS = 4, FF_GET_PARAMETER_NAME = 5,
                   FF_GET_PARAMETER_DEFAULT = 6, FF_SET_PARAMETER = 8, FF_GET_PLUGIN_CAPS = 10,
                   FF_GET_PARAMETER_TYPE = 15, FF_PROCESS_OPENGL = 17, FF_INSTANTIATE_GL = 18,
                   FF_DEINSTANTIATE_GL = 19, FF_SET_TIME = 20, FF_RESIZE = 23, FF_INITIALISE_V2 = 34,
                   FF_SET_BEATINFO = 38, FF_SET_HOSTINFO = 39, FF_GET_RANGE = 41;

// Plugin types.
constexpr FFUInt32 FF_EFFECT = 0, FF_SOURCE = 1, FF_MIXER = 2;

// Capabilities.
constexpr FFUInt32 FF_CAP_MINIMUM_INPUT_FRAMES = 10, FF_CAP_MAXIMUM_INPUT_FRAMES = 11;

// Parameter types.
constexpr FFUInt32 FF_TYPE_BOOLEAN = 0, FF_TYPE_EVENT = 1, FF_TYPE_RED = 2, FF_TYPE_GREEN = 3, FF_TYPE_BLUE = 4,
                   FF_TYPE_XPOS = 5, FF_TYPE_YPOS = 6, FF_TYPE_STANDARD = 10, FF_TYPE_OPTION = 11,
                   FF_TYPE_BUFFER = 12, FF_TYPE_INTEGER = 13, FF_TYPE_FILE = 14, FF_TYPE_TEXT = 100,
                   FF_TYPE_HUE = 200, FF_TYPE_SATURATION = 201, FF_TYPE_BRIGHTNESS = 202, FF_TYPE_ALPHA = 203;

struct PluginInfoStruct {
  FFUInt32 APIMajorVersion;
  FFUInt32 APIMinorVersion;
  char PluginUniqueID[4];
  char PluginName[16];
  FFUInt32 PluginType;
};

struct SetParameterStruct {
  FFUInt32 ParameterNumber;
  FFMixed NewParameterValue;
};

struct SetBeatinfoStruct {
  float bpm;
  float barPhase;
};

struct SetHostinfoStruct {
  const char* name;
  const char* version;
};

struct RangeStruct {
  float min, max;
};

struct GetRangeStruct {
  FFUInt32 parameterNumber;
  RangeStruct range;
};

struct FFGLViewportStruct {
  unsigned int x, y, width, height;
};

struct FFGLTextureStruct {
  FFUInt32 Width, Height;
  FFUInt32 HardwareWidth, HardwareHeight;
  unsigned int Handle;
};

struct ProcessOpenGLStruct {
  FFUInt32 numInputTextures;
  FFGLTextureStruct** inputTextures;
  unsigned int HostFBO;
};

inline FFMixed mixedU(FFUInt32 v) { FFMixed m; m.PointerValue = nullptr; m.UIntValue = v; return m; }
inline FFMixed mixedP(void* p) { FFMixed m; m.PointerValue = p; return m; }

}  // namespace palantir::ffgl
