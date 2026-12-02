// Composition data model — pure data, no GL. Mirrors the shape documented in
// docs/plan/01-architecture.md §3 (Composition → Layers × Columns → Clips).
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/isf_meta.h"
#include "core/ltc.h"
#include "core/output.h"
#include "core/param.h"

namespace palantir::core {

enum class BlendMode : int {
  Normal, Add, Screen, Multiply, Overlay, Difference, Lighten, Darken, Subtract, Count
};
const char* blendModeName(BlendMode m);

enum class Quantize : int { Off, Beat, Bar, Count };

// A/B crossfader: layers on side A fade out as the fader moves to B.
enum class CrossfadeSide : int { None, A, B, Count };
enum class CrossfadeCurve : int { Linear, ConstantPower, Count };
const char* crossfadeSideName(CrossfadeSide s);
// Gain for a layer on `side` at fader position x (0 = all A, 1 = all B).
float crossfadeGain(CrossfadeSide side, CrossfadeCurve curve, float x);
const char* quantizeName(Quantize q);
double quantizeBeats(Quantize q);  // grid size in beats (0 = off)

// Spout / Ndi / Camera: path holds the sender, source or capture device name.
enum class SourceKind { Generator, Movie, Spout, Ndi, Camera };
inline bool isLiveSource(SourceKind k) { return k == SourceKind::Spout || k == SourceKind::Ndi || k == SourceKind::Camera; }

// How a clip's playhead maps to movie frames.
// OnceClear: a movie plays once, then its layer clears (stored as an int: append only).
enum class PlayMode : int { Loop, Bounce, OnceHold, RandomBeat, OnceClear, Count };

// How a layer changes from one clip to the next over its transition time.
enum class TransitionStyle : int { Crossfade, Additive, Dip, Wipe, Count };
const char* transitionStyleName(TransitionStyle s);
const char* playModeName(PlayMode m);
// Frame index for a playhead position (seconds). RandomBeat jumps to a pseudo-random
// frame on every beat. Pure function, used by the renderer and tests.
size_t movieFrame(PlayMode mode, double positionSeconds, size_t frames, double fps, double beats);

enum class AutopilotMode : int { Off, Next, Random, Count };
const char* autopilotModeName(AutopilotMode m);

struct Autopilot {
  AutopilotMode mode = AutopilotMode::Off;
  bool inBeats = true;  // amount is beats (true) or seconds (false)
  float amount = 8.f;
};

constexpr int kCueSlots = 4;

struct ClipSource {
  SourceKind kind = SourceKind::Generator;
  std::filesystem::path path;  // .fs ISF shader or .mov Hap movie
};

// An ISF filter in a chain. Output is mixed with the input by `mix` (dry/wet).
struct Effect {
  uint64_t id = 0;
  std::string name;
  std::filesystem::path path;
  bool bypassed = false;
  Param mix;
  std::vector<Param> params;
};

struct Clip {
  uint64_t id = 0;
  std::string name;
  ClipSource source;
  Param speed;               // playback rate multiplier (modulatable)
  Param volume;              // sound level of a movie's audio track, 0..1 (modulatable; id 0 = not set: full)
  bool reverse = false;
  PlayMode playMode = PlayMode::Loop;
  double cues[kCueSlots] = {-1, -1, -1, -1};  // seconds into the clip; -1 = unset
  // Timecode chase: the playhead follows incoming LTC instead of running freely.
  // Clip time 0 is at `chaseStart`; before it the clip holds its first frame.
  bool chaseTimecode = false;
  Timecode chaseStart;
  // Transition into this clip: its own time and style instead of the layer's.
  bool ownTransition = false;
  float transitionSeconds = 0.5f;
  TransitionStyle transitionStyle = TransitionStyle::Crossfade;
  std::filesystem::path transitionPlugin;  // an FFGL mixer used instead of transitionStyle (empty = built-in)
  std::vector<Param> params;  // generator inputs (ISF); empty for movies
  std::vector<Effect> effects;
};

struct Layer {
  uint64_t id = 0;
  std::string name;
  Param opacity;                           // the picture only
  Param volume;                            // sound of the layer's movie clips, 0..1 (independent of opacity)
  BlendMode blend = BlendMode::Normal;
  // An FFGL mixer plugin (.dll) used as the blend mode instead of `blend` (empty = built-in).
  // It gets the layers below and this layer as its two inputs; its parameters are blendParams.
  std::filesystem::path blendPlugin;
  std::vector<Param> blendParams;
  bool bypassed = false;
  bool solo = false;                       // when any layer is solo, only solo layers show
  CrossfadeSide crossfade = CrossfadeSide::None;
  uint64_t group = 0;                      // LayerGroup id, 0 = none
  std::vector<std::optional<Clip>> clips;  // one slot per column
  std::vector<Effect> effects;
  float transitionSeconds = 0.f;           // crossfade when switching clips (0 = cut)
  TransitionStyle transitionStyle = TransitionStyle::Crossfade;
  // An FFGL mixer plugin used as the transition instead of transitionStyle (empty = built-in):
  // its inputs are the outgoing and incoming clips, and its mix parameter runs from 0 to 1.
  std::filesystem::path transitionPlugin;
  Autopilot autopilot;
  // --- play state (not undone) ---
  int activeColumn = -1;                   // -1 = nothing playing, kHeld = `held` keeps playing
  std::optional<Clip> held;                // clip from another deck that is still playing
  double triggeredAt = 0;                  // engine time when the active clip started
  double startOffset = 0;                  // playhead (s) at triggeredAt, e.g. a cue point
  int prevColumn = -1;                     // clip fading out during a transition
  double prevTriggeredAt = 0, prevStartOffset = 0;
  double transitionStart = -1;             // engine time the crossfade began
  float fadeSeconds = 0.f;                 // the running transition's time and style (the
  TransitionStyle fadeStyle = TransitionStyle::Crossfade;  // incoming clip's, or the layer's)
  std::filesystem::path fadePlugin;        // the running transition's FFGL mixer (empty = fadeStyle)
};

// Layers can be grouped: the group's opacity and bypass apply to all members.
struct LayerGroup {
  uint64_t id = 0;
  std::string name;
  Param opacity;
  bool bypassed = false;
};

struct Column {
  uint64_t id = 0;
  std::string name;
};

// Fires a column when incoming timecode passes `at` (timecoded shows).
struct TimecodeCue {
  uint64_t id = 0;
  Timecode at;
  int column = 0;  // 0-based
  std::string name;
  bool operator==(const TimecodeCue&) const = default;
};
// Playhead (seconds into the clip) of a clip chasing timecode, never negative.
inline double chasePosition(const Timecode& start, double timecodeSeconds, double fps) {
  const double p = timecodeSeconds - start.toSeconds(fps);
  return p > 0 ? p : 0;
}
// Columns of the cues passed when timecode advances from prev to cur (seconds).
// Jumps (backwards, or more than 2 s forwards) fire nothing.
std::vector<int> cuesBetween(const std::vector<TimecodeCue>& cues, double prev, double cur, double fps);

constexpr int kHeld = -2;  // Layer::activeColumn value: playing a clip held over from another deck

// A deck is a separate set of columns and clips sharing the same layers.
// The active deck's content lives in Composition::columns / Layer::clips;
// inactive decks keep theirs here (keyed by layer id).
struct Deck {
  uint64_t id = 0;
  std::string name;
  std::vector<Column> columns;
  std::map<uint64_t, std::vector<std::optional<Clip>>> clips;
};

struct Composition {
  std::string name = "Untitled";
  int width = 1920, height = 1080;
  Param master;
  Param crossfader;  // 0 = side A, 1 = side B
  CrossfadeCurve crossfadeCurve = CrossfadeCurve::ConstantPower;
  std::vector<LayerGroup> groups;
  std::vector<Deck> decks;  // at least one; decks[activeDeck] holds only its name while active
  int activeDeck = 0;
  Quantize quantize = Quantize::Off;
  std::vector<Layer> layers;  // index 0 = bottom layer
  std::vector<Column> columns;
  std::vector<Effect> effects;
  std::vector<TimecodeCue> timecodeCues;
  OutputSetup output;  // advanced output: screens/slices and LED fixtures (empty = plain output window)
  uint64_t nextId = 1;

  uint64_t newId() { return nextId++; }
  const LayerGroup* groupById(uint64_t id) const;
  // The clip a layer is showing (grid clip, or a held clip from another deck).
  const Clip* playingClip(const Layer& l) const;
  bool anySolo() const;
  const Clip* clipAt(int layer, int column) const;
  Clip* clipAt(int layer, int column);
};

// Builds Params for an ISF file's non-image inputs, allocating ids from `c`.
std::vector<Param> paramsFromIsf(const IsfMeta& meta, Composition& c);
Layer makeLayer(Composition& c, std::string name, size_t columns);
LayerGroup makeGroup(Composition& c, std::string name);
// Opacity multiplier from groups, solo, bypass and the crossfader (0 = hidden), given evaluated params.
float layerVisibility(const Composition& c, const Layer& l, const ModContext& mod);
Composition makeDefaultComposition(int layers, int columns);

// Visits every Param in the composition (layer opacity, master, clip, effect params).
template <class Fn>
void forEachParam(Composition& c, Fn&& fn) {
  auto effects = [&](std::vector<Effect>& fx) {
    for (auto& e : fx) { fn(e.mix); for (auto& p : e.params) fn(p); }
  };
  fn(c.master);
  fn(c.crossfader);
  for (auto& g : c.groups) fn(g.opacity);
  effects(c.effects);
  for (auto& l : c.layers) {
    fn(l.opacity);
    fn(l.volume);
    for (auto& p : l.blendParams) fn(p);
    effects(l.effects);
    for (auto& slot : l.clips)
      if (slot) { fn(slot->speed); if (slot->volume.id) fn(slot->volume); for (auto& p : slot->params) fn(p); effects(slot->effects); }
  }
}

}  // namespace palantir::core
