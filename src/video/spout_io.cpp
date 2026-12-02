#include "video/spout_io.h"

#ifdef _WIN32
#include "Spout.h"
#include "SpoutSenderNames.h"

#include <set>
#endif

namespace palantir::video {

#ifdef _WIN32

std::vector<std::string> spoutSenders() {
  // Only the shared list of sender names: a whole Spout object would set up DirectX and
  // OpenGL sharing just to read it (about 18 ms, a visible hitch every time it was listed).
  spoutSenderNames list;
  std::set<std::string> found;
  std::vector<std::string> names;
  if (list.GetSenderNames(&found)) names.assign(found.begin(), found.end());
  return names;
}

struct SpoutSender::Impl {
  Spout spout;
  std::string name;
  bool active = false;
};

SpoutSender::SpoutSender() : impl_(std::make_unique<Impl>()) {}
SpoutSender::~SpoutSender() { release(); }

bool SpoutSender::send(const std::string& name, GLuint tex, int w, int h) {
  if (impl_->active && name != impl_->name) release();
  if (!impl_->active) {
    impl_->spout.SetSenderName(name.c_str());
    impl_->name = name;
  }
  // bInvert = true: our texture is bottom-up; Spout receivers expect top-down.
  impl_->active = impl_->spout.SendTexture(tex, GL_TEXTURE_2D, static_cast<unsigned>(w), static_cast<unsigned>(h), true, 0);
  return impl_->active;
}

void SpoutSender::release() {
  if (!impl_) return;
  impl_->spout.ReleaseSender();
  impl_->active = false;
}

bool SpoutSender::active() const { return impl_->active; }

struct SpoutReceiver::Impl {
  Spout spout;
  std::string sender;
  GLuint tex = 0;
  int w = 0, h = 0;
  bool connected = false;
};

SpoutReceiver::SpoutReceiver() : impl_(std::make_unique<Impl>()) {}

SpoutReceiver::~SpoutReceiver() {
  impl_->spout.ReleaseReceiver();
  if (impl_->tex) gl::glDeleteTextures(1, &impl_->tex);
}

bool SpoutReceiver::receive(const std::string& sender) {
  Impl& r = *impl_;
  if (sender != r.sender) {
    r.spout.ReleaseReceiver();
    r.spout.SetReceiverName(sender.c_str());
    r.sender = sender;
    r.connected = false;
  }
  if (!r.tex) {
    gl::glGenTextures(1, &r.tex);
    gl::glBindTexture(GL_TEXTURE_2D, r.tex);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  // Receive without inverting: the texture stays top-down like other sources (Hap).
  if (!r.spout.ReceiveTexture(r.tex, GL_TEXTURE_2D, false, 0)) { r.connected = false; return false; }
  if (r.spout.IsUpdated()) {
    // Sender size changed (or first connect): resize and receive again next frame.
    r.w = static_cast<int>(r.spout.GetSenderWidth());
    r.h = static_cast<int>(r.spout.GetSenderHeight());
    gl::glBindTexture(GL_TEXTURE_2D, r.tex);
    gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA8), r.w, r.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    r.connected = false;
    return false;
  }
  r.connected = r.w > 0 && r.h > 0;
  return r.connected;
}

GLuint SpoutReceiver::texture() const { return impl_->tex; }
int SpoutReceiver::width() const { return impl_->w; }
int SpoutReceiver::height() const { return impl_->h; }

#else

std::vector<std::string> spoutSenders() { return {}; }
struct SpoutSender::Impl {};
SpoutSender::SpoutSender() : impl_(std::make_unique<Impl>()) {}
SpoutSender::~SpoutSender() = default;
bool SpoutSender::send(const std::string&, GLuint, int, int) { return false; }
void SpoutSender::release() {}
bool SpoutSender::active() const { return false; }
struct SpoutReceiver::Impl {};
SpoutReceiver::SpoutReceiver() : impl_(std::make_unique<Impl>()) {}
SpoutReceiver::~SpoutReceiver() = default;
bool SpoutReceiver::receive(const std::string&) { return false; }
GLuint SpoutReceiver::texture() const { return 0; }
int SpoutReceiver::width() const { return 0; }
int SpoutReceiver::height() const { return 0; }

#endif

}  // namespace palantir::video
