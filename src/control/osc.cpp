#include "control/osc.h"

#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using socklen_t = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace palantir::control {
namespace {

constexpr uintptr_t kInvalid = ~uintptr_t(0);

void pad4(std::vector<uint8_t>& b) { while (b.size() % 4) b.push_back(0); }
void putString(std::vector<uint8_t>& b, const std::string& s) {
  b.insert(b.end(), s.begin(), s.end());
  b.push_back(0);
  pad4(b);
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}
uint32_t get32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

// Reads a padded OSC string at `pos`; advances pos. False if it runs off the end.
bool getString(const uint8_t* d, size_t n, size_t& pos, std::string& out) {
  const size_t start = pos;
  while (pos < n && d[pos] != 0) ++pos;
  if (pos >= n) return false;
  out.assign(reinterpret_cast<const char*>(d + start), pos - start);
  pos = (pos + 4) & ~size_t(3);
  return pos <= n;
}

bool decodeMessage(const uint8_t* d, size_t n, std::vector<OscMessage>& out) {
  size_t pos = 0;
  OscMessage m;
  if (!getString(d, n, pos, m.address) || m.address.empty() || m.address[0] != '/') return false;
  std::string tags;
  if (pos < n && !getString(d, n, pos, tags)) return false;
  for (size_t i = 1; i < tags.size(); ++i) {  // tags[0] == ','
    OscArg a;
    a.type = tags[i];
    switch (a.type) {
      case 'f': {
        if (pos + 4 > n) return false;
        const uint32_t v = get32(d + pos);
        std::memcpy(&a.f, &v, 4);
        pos += 4;
        break;
      }
      case 'i':
        if (pos + 4 > n) return false;
        a.i = static_cast<int32_t>(get32(d + pos));
        pos += 4;
        break;
      case 's':
        if (!getString(d, n, pos, a.s)) return false;
        break;
      case 'T': case 'F': break;
      default: return false;  // unsupported type: drop the message
    }
    m.args.push_back(std::move(a));
  }
  out.push_back(std::move(m));
  return true;
}

}  // namespace

float OscArg::asFloat() const {
  switch (type) {
    case 'f': return f;
    case 'i': return static_cast<float>(i);
    case 'T': return 1.f;
    case 'F': return 0.f;
    default: return 0.f;
  }
}

std::vector<uint8_t> encodeOsc(const OscMessage& m) {
  std::vector<uint8_t> b;
  putString(b, m.address);
  std::string tags = ",";
  for (auto& a : m.args) tags += a.type;
  putString(b, tags);
  for (auto& a : m.args) {
    if (a.type == 'f') { uint32_t v; std::memcpy(&v, &a.f, 4); put32(b, v); }
    else if (a.type == 'i') put32(b, static_cast<uint32_t>(a.i));
    else if (a.type == 's') putString(b, a.s);
  }
  return b;
}

bool decodeOsc(const uint8_t* d, size_t n, std::vector<OscMessage>& out) {
  if (n < 4 || n % 4) return false;
  if (n >= 16 && std::memcmp(d, "#bundle", 8) == 0) {
    size_t pos = 16;  // "#bundle\0" + 8-byte timetag (ignored: handle immediately)
    while (pos + 4 <= n) {
      const uint32_t size = get32(d + pos);
      pos += 4;
      if (size > n - pos || !decodeOsc(d + pos, size, out)) return false;
      pos += size;
    }
    return pos == n;
  }
  return decodeMessage(d, n, out);
}

// ---- UDP ------------------------------------------------------------------------

UdpSocket::UdpSocket() : sock_(kInvalid) {
#ifdef _WIN32
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
}

UdpSocket::~UdpSocket() {
  close();
#ifdef _WIN32
  WSACleanup();
#endif
}

bool UdpSocket::bind(uint16_t port, std::string& error, bool shared) {
  close();
  const auto s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
  if (s == INVALID_SOCKET) { error = "socket() failed"; return false; }
  u_long nonblocking = 1;
  ioctlsocket(s, FIONBIO, &nonblocking);
#else
  if (s < 0) { error = "socket() failed"; return false; }
  fcntl(s, F_SETFL, O_NONBLOCK);
#endif
  if (shared) {
    int yes = 1;
#ifdef _WIN32
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
#else
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
  }
  sock_ = static_cast<uintptr_t>(s);
  if (port != 0) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
      error = "port " + std::to_string(port) + " is in use or unavailable";
      close();
      return false;
    }
    bound_ = true;
  }
  return true;
}

void UdpSocket::close() {
  if (sock_ == kInvalid) return;
#ifdef _WIN32
  closesocket(static_cast<SOCKET>(sock_));
#else
  ::close(static_cast<int>(sock_));
#endif
  sock_ = kInvalid;
  bound_ = false;
}

size_t UdpSocket::receive(uint8_t* buf, size_t cap) {
  if (!bound_) return 0;
  sockaddr_in from{};
  socklen_t len = sizeof from;
#ifdef _WIN32
  const int r = ::recvfrom(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(buf), static_cast<int>(cap), 0,
                           reinterpret_cast<sockaddr*>(&from), &len);
#else
  const auto r = ::recvfrom(static_cast<int>(sock_), buf, cap, 0, reinterpret_cast<sockaddr*>(&from), &len);
#endif
  return r > 0 ? static_cast<size_t>(r) : 0;
}

size_t UdpSocket::receiveFrom(uint8_t* buf, size_t cap, std::string& fromIp) {
  if (!bound_) return 0;
  sockaddr_in from{};
  socklen_t len = sizeof from;
#ifdef _WIN32
  const int r = ::recvfrom(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(buf), static_cast<int>(cap), 0,
                           reinterpret_cast<sockaddr*>(&from), &len);
#else
  const auto r = ::recvfrom(static_cast<int>(sock_), buf, cap, 0, reinterpret_cast<sockaddr*>(&from), &len);
#endif
  if (r <= 0) return 0;
  char ip[INET_ADDRSTRLEN] = {};
  inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
  fromIp = ip;
  return static_cast<size_t>(r);
}

std::string localIPv4() {
  // "Connecting" a UDP socket picks the outgoing interface without sending anything.
  UdpSocket probe;  // initializes Winsock for the duration
  const auto s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
  if (s == INVALID_SOCKET) return "";
#else
  if (s < 0) return "";
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(6454);
  inet_pton(AF_INET, "192.0.2.1", &addr.sin_addr);  // TEST-NET-1: never a real host, goes via the default route
  std::string out;
  if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0) {
    sockaddr_in local{};
    socklen_t len = sizeof local;
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
      char ip[INET_ADDRSTRLEN] = {};
      inet_ntop(AF_INET, &local.sin_addr, ip, sizeof ip);
      out = ip;
    }
  }
#ifdef _WIN32
  closesocket(s);
#else
  ::close(s);
#endif
  return out == "0.0.0.0" ? "" : out;
}

void UdpSocket::enableBroadcast() {
  if (sock_ == kInvalid) {
    std::string err;
    if (!bind(0, err)) return;
  }
  int yes = 1;
#ifdef _WIN32
  setsockopt(static_cast<SOCKET>(sock_), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof yes);
#else
  setsockopt(static_cast<int>(sock_), SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
#endif
}

bool UdpSocket::sendTo(const std::string& host, uint16_t port, const std::vector<uint8_t>& data) {
  if (sock_ == kInvalid) {
    std::string err;
    if (!bind(0, err)) return false;  // unbound sender socket
  }
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) return false;
#ifdef _WIN32
  return ::sendto(static_cast<SOCKET>(sock_), reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()),
                  0, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == static_cast<int>(data.size());
#else
  return ::sendto(static_cast<int>(sock_), data.data(), data.size(), 0, reinterpret_cast<sockaddr*>(&addr), sizeof addr) ==
         static_cast<ssize_t>(data.size());
#endif
}

}  // namespace palantir::control
