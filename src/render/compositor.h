// Compositor: turns the Composition into textures each frame.
//
//   per layer (bottom → top):
//     active clip → clip effects → layer effects → blend into comp (ping-pong)
//   comp → composition effects → × master opacity → final RT
//
// Parameters are evaluated (manual / timeline / BPM / audio) every frame from
// the ModContext. Owns per-clip and per-effect GPU resources keyed by id;
// resources for objects that left the model are released by collect().
#pragma once

#include <cstdint>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/model.h"
#include "media/hap_player.h"
#include "media/video_file.h"
#include "audio/audio_output.h"
#include "render/gl.h"
#include "render/ffgl_host.h"
#include "render/frame_timer.h"
#include "render/graph_renderer.h"
#include "render/isf.h"
#include "video/camera_io.h"
#include "video/ndi_io.h"
#include "video/spout_io.h"

namespace palantir::render {

struct RenderTarget {
  GLuint fbo = 0, tex = 0;
  int w = 0, h = 0;
  bool create(int width, int height);
  void destroy();
};

class Compositor {
 public:
  bool init(std::string& error);
  void shutdown();

  // Renders the whole composition at engine time `now` into finalTexture().
  void render(const core::Composition& comp, double now, const core::ModContext& mod);
  GLuint finalTexture() const { return final_.tex; }
  // Why a layer's FFGL mixer plugin can't be used ("" if fine or none).
  std::string mixerError(uint64_t layerId) const;
  // Why a layer's transition FFGL mixer can't be used ("" if fine or none).
  std::string transitionMixerError(uint64_t layerId) const;
  // This frame's audio for ISF `audio` / `audioFFT` inputs: interleaved stereo samples
  // (-1..1, oldest first) and spectrum levels (0..1, low to high).
  void setAudio(const std::vector<float>& stereo, const std::vector<float>& spectrum);
  GLuint audioWaveTexture() const { return audioWaveTex_; }
  GLuint audioFftTexture() const { return audioFftTex_; }
  int width() const { return final_.w; }
  int height() const { return final_.h; }

  // Current playhead (seconds into the clip) of a layer's active clip; 0 if none.
  double playhead(uint64_t layerId) const;
  // Incoming LTC for clips set to chase timecode (nothing = no signal: they hold their frame).
  void setTimecode(std::optional<double> seconds, double fps) { tcSeconds_ = seconds; tcFps_ = fps > 0 ? fps : 30; }
  // Length of a movie clip in seconds (0 for generators or unknown).
  double clipDuration(const core::Clip& clip);

  // Preview: renders `clip` (a grid clip or a library file) on its own, with its clip
  // effects, `clipTime` seconds into it, and returns the texture (0 if nothing to show).
  // Uses its own decoder, so previewing a clip that is also playing doesn't disturb it.
  static constexpr uint64_t kPreviewClipId = 1ull << 62;
  GLuint renderPreview(const core::Clip& clip, double clipTime);
  int previewWidth() const { return preview_[0].w; }
  int previewHeight() const { return preview_[0].h; }

  // Thumbnail for a clip, or 0 if not ready yet. Renders lazily.
  GLuint thumbnail(const core::Clip& clip);
  // Bottom-up RGBA pixels of a clip thumbnail (false if not ready).
  bool readThumbnailRGBA(const core::Clip& clip, std::vector<unsigned char>& rgba, int& w, int& h);
  // Last load error for a clip or effect id (empty when fine).
  std::string errorFor(uint64_t id) const;

  // Reloads ISF shaders and node graphs whose files changed on disk (keeps the old
  // program on errors). Returns the number reloaded.
  int reloadChangedShaders();
  // Graph files reloaded since the last call (their params may have changed).
  std::vector<std::filesystem::path> takeReloadedGraphs() { return std::move(reloadedGraphs_); }

  // Drops resources for clips/effects no longer in `comp`. Call when the model changes.
  void collect(const core::Composition& comp);
  // Drops clips and effects that failed to load, so they load again next frame
  // (after missing media reappears or is relinked).
  void retryFailed();
  // Per-stage CPU/GPU timing (the app also times its UI and present with it).
  FrameTimer& timer() { return timer_; }
  // Movie frames drawn since the last call: on time (the frame the playhead asked
  // for) or late (an older frame, because decoding had not caught up).
  struct MovieStats { uint64_t onTime = 0, late = 0; };
  MovieStats takeMovieStats() { MovieStats m = movieStats_; movieStats_ = {}; return m; }
  // Layers (by id) whose "play once & clear" clip ended this frame: the app clears them.
  std::vector<uint64_t> takeEndedLayers() { return std::move(endedLayers_); }
  // Sound of the movie clips on the output this frame (for audio::AudioOutput::setVoices).
  const std::vector<audio::Voice>& audioVoices() const { return voices_; }
  // The preview clip's sound at full level, while the preview is shown (nullptr otherwise).
  const audio::Voice* previewVoice() const;
  // A movie file's sound track once decoded (in the background); nullptr until then or if none.
  std::shared_ptr<const media::PcmTrack> audioTrack(const std::filesystem::path& path);

  // Draws `tex` to the currently bound framebuffer as a fullscreen triangle.
  // `vao` must belong to the current context (VAOs are not shared).
  void drawTexture(GLuint tex, GLuint vao, int viewportW, int viewportH, bool fit, int srcW, int srcH);
  bool readFinalPixels(std::vector<unsigned char>& rgb);

  // Advanced output: renders each screen's slices (call after render()).
  void renderOutputs(const core::Composition& comp);
  size_t screenCount() const { return screens_.size(); }
  GLuint screenTexture(size_t i) const { return i < screens_.size() ? screens_[i].tex : 0; }
  int screenWidth(size_t i) const { return i < screens_.size() ? screens_[i].w : 0; }
  int screenHeight(size_t i) const { return i < screens_.size() ? screens_[i].h : 0; }
  bool readScreenRGBA(size_t i, std::vector<unsigned char>& rgba);
  // Samples the final composition at normalized (top-left origin) points; 3 bytes each.
  void sampleFinal(const std::vector<core::Vec2>& points, std::vector<uint8_t>& rgb);
  // Bottom-up RGBA readback of the final frame (for recording).
  bool readFinalRGBA(std::vector<unsigned char>& rgba);

 private:
  struct ClipRes {
    std::unique_ptr<isf::Shader> isf;
    isf::PassState pass;
    std::unique_ptr<media::HapPlayer> hap;
    std::unique_ptr<media::VideoFilePlayer> video;  // ordinary video (H.264 .mp4 etc.) via Media Foundation
    media::VideoFileInfo vinfo;                      // ... once the file is open (vinfoReady)
    bool vinfoReady = false;
    bool videoIdle = false;                          // trimmed: only the shown frame kept
    size_t startFrame = 0;                           // where the clip starts (its last frame in reverse)
    std::unique_ptr<video::SpoutReceiver> spout;
    std::unique_ptr<video::NdiReceiver> ndi;
    std::unique_ptr<video::CameraReceiver> camera;
    std::unique_ptr<GraphInstance> graph;
    std::unique_ptr<FfglInstance> ffgl;  // FFGL source plugin (generator clip)
    GLuint hapTex = 0, hapAlphaTex = 0;  // alpha: Hap Q Alpha's second (RGTC1) plane
    int texW = 0, texH = 0;  // padded to multiples of 4
    bool hasFrame = false;
    std::vector<uint8_t> dxt;
    RenderTarget thumb;
    bool thumbDone = false;
    std::string error;
    bool failed = false;
    core::ClipSource source;  // what this was loaded from: a different path reloads it
    size_t shownFrame = SIZE_MAX;  // movie frame in hapTex
    int lastPlayed = 0;            // frameIndex_ when last drawn for playback (not as a thumbnail)
    bool trimmed = true;           // decoded-frame cache released
  };
  struct EffectRes {
    std::unique_ptr<isf::Shader> isf;
    isf::PassState pass;
    std::unique_ptr<FfglInstance> ffgl;
    std::unique_ptr<GraphInstance> graph;
    std::string error;
    std::filesystem::path path;  // what this was loaded from
  };

  ClipRes& resFor(const core::Clip& clip);
  static void destroyRes(ClipRes& r);
  static void destroyRes(EffectRes& r);
  EffectRes& resFor(const core::Effect& fx);
  // Renders clip into `target`; returns false if nothing was drawn.
  bool renderClip(const core::Clip& clip, ClipRes& r, double position, const RenderTarget& target);
  // Integrates a clip's playhead for one play-through (clip id + trigger time) by speed × dt.
  double advance(const core::Clip& clip, double triggeredAt, double startOffset, double now);
  FrameTimer timer_;
  MovieStats movieStats_;
  std::optional<double> tcSeconds_;  // incoming timecode (seconds), for clips that chase it
  double tcFps_ = 30;
  void mixInto(GLuint dry, GLuint wet, float amount, const RenderTarget& target);
  void pumpMovie(ClipRes& r, size_t frame, bool readAhead);
  void pumpVideo(ClipRes& r, size_t frame);
  bool videoReady(ClipRes& r);
  // Runs `chain` on rts[cur]; returns the index of the target holding the result.
  int applyChain(const std::vector<core::Effect>& chain, RenderTarget* rts[3], int cur, double now);
  void drawFullscreen();
  void drawSlice(const core::Slice& slice, GLuint source, bool straightAlpha, float gain);

  std::map<uint64_t, ClipRes> clips_;
  std::map<uint64_t, EffectRes> effects_;
  struct PlayState { double pos = 0, lastNow = 0; bool used = false; };
  std::map<std::pair<uint64_t, double>, PlayState> play_;
  std::map<uint64_t, double> layerPlayhead_;
  RenderTarget preview_[3];
  RenderTarget compA_, compB_, scratch_, fxA_, fxB_, trans_, final_, ledRT_;
  std::vector<RenderTarget> screens_;
  std::map<int, RenderTarget> layerOut_;  // per-layer images for slices that route a single layer
  // Per-group composites for slices that route a layer group (ping-pong pair).
  struct GroupOut {
    RenderTarget t[2];
    int front = 0;
  };
  std::map<uint64_t, GroupOut> groupOut_;
  // FFGL mixer plugins used as layer blend modes, by layer id.
  struct MixerRes {
    std::unique_ptr<FfglInstance> ffgl;
    std::filesystem::path path;
    std::string error;
  };
  std::map<uint64_t, MixerRes> mixers_;
  // FFGL mixers used as clip transitions, by layer id. `params` are the plugin's own, at their
  // defaults, except the one that drives the transition (`progress`), set to 0..1.
  struct TransMixerRes {
    std::unique_ptr<FfglInstance> ffgl;
    std::filesystem::path path;
    std::vector<core::Param> params;
    int progress = -1;
    std::string error;
  };
  std::map<uint64_t, TransMixerRes> transMixers_;
  // Runs the layer's running transition mixer from `from` to `to` at t; false if it can't.
  bool mixerTransition(const core::Layer& layer, GLuint from, GLuint to, float t, const RenderTarget& target);
  RenderTarget mixOut_;
  // Blends `layerTex` over `base` into `dst` with the layer's blend mode or FFGL mixer.
  void blendLayer(const core::Layer& layer, GLuint base, GLuint layerTex, float opacity, const RenderTarget& dst);
  std::vector<bool> routed_;              // which layers some slice routes this frame
  GLuint sliceProg_ = 0, sliceVao_ = 0, sliceVbo_ = 0;
  std::vector<float> sliceVerts_;
  std::vector<unsigned char> ledPixels_;
  double ledReadAt_ = -1;
  GLuint vao_ = 0;
  GLuint movieProg_ = 0, blendProg_ = 0, masterProg_ = 0, blitProg_ = 0, mixProg_ = 0, transProg_ = 0;
  // Draws the transition from `from` to `to` at progress t (0..1) in `style` into `target`.
  void transitionInto(GLuint from, GLuint to, float t, core::TransitionStyle style, const RenderTarget& target);
  std::vector<uint64_t> endedLayers_;
  struct AudioLoad {
    std::atomic<bool> done{false};
    std::shared_ptr<const media::PcmTrack> pcm;
    std::string error;
  };
  std::map<std::filesystem::path, std::shared_ptr<AudioLoad>> audioLoads_;
  std::vector<audio::Voice> voices_;
  // Adds the sound of `clip` (a movie) at playhead `pos` to voices_.
  void addVoice(const core::Clip& clip, double triggeredAt, double pos, float gain);
  bool makeVoice(const core::Clip& clip, double triggeredAt, double pos, float gain, audio::Voice& out);
  audio::Voice previewVoice_;
  std::filesystem::path previewSource_;  // the previewed file: its sound track is kept loaded
  int previewVoiceFrame_ = -10;  // "play once & clear" clips that reached their end
  std::vector<std::filesystem::path> reloadedGraphs_;
  int frameIndex_ = 0;
  double lastNow_ = 0;
  GLuint audioWaveTex_ = 0, audioFftTex_ = 0;
  std::vector<float> audioUpload_;
  core::ModContext mod_;
};

}  // namespace palantir::render
