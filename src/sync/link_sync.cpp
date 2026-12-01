#include "sync/link_sync.h"

#include <cmath>

#include <ableton/Link.hpp>

namespace palantir::sync {

struct LinkSync::Impl {
  explicit Impl(double bpm) : link(bpm), lastBpm(bpm) {}
  ableton::Link link;
  double lastBpm;  // tempo as of the last update (from the session or pushed to it)
};

LinkSync::LinkSync(double bpm) : impl_(std::make_unique<Impl>(bpm)) {}
LinkSync::~LinkSync() { impl_->link.enable(false); }

void LinkSync::enable(bool on) { impl_->link.enable(on); }
bool LinkSync::enabled() const { return impl_->link.isEnabled(); }
int LinkSync::peers() const { return static_cast<int>(impl_->link.numPeers()); }

void LinkSync::setTempo(double bpm) {
  auto state = impl_->link.captureAppSessionState();
  state.setTempo(bpm, impl_->link.clock().micros());
  impl_->link.commitAppSessionState(state);
  impl_->lastBpm = bpm;
}

LinkSync::State LinkSync::update(double localBpm) {
  // A local edit: Palantir's tempo moved away from what we last saw.
  if (std::abs(localBpm - impl_->lastBpm) > 1e-3) setTempo(localBpm);
  const auto now = impl_->link.clock().micros();
  const auto state = impl_->link.captureAppSessionState();
  State s;
  s.bpm = state.tempo();
  s.beats = state.beatAtTime(now, kQuantum);
  impl_->lastBpm = s.bpm;
  return s;
}

}  // namespace palantir::sync
