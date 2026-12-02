#include "api/http_server.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using SockT = SOCKET;
#define PL_CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SockT = int;
#define PL_CLOSESOCK ::close
#endif

namespace palantir::api {
namespace {

constexpr size_t kMaxRequest = 16u << 20;

void setNonBlocking(SockT s) {
#ifdef _WIN32
  u_long nb = 1;
  ioctlsocket(s, FIONBIO, &nb);
#else
  fcntl(s, F_SETFL, O_NONBLOCK);
#endif
}

bool wouldBlock() {
#ifdef _WIN32
  return WSAGetLastError() == WSAEWOULDBLOCK;
#else
  return errno == EWOULDBLOCK || errno == EAGAIN;
#endif
}

const char* reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    default: return "OK";
  }
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

}  // namespace

// ---- utilities ---------------------------------------------------------------------

std::string sha1(const std::string& data) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::string msg = data;
  const uint64_t bits = static_cast<uint64_t>(data.size()) * 8;
  msg.push_back(static_cast<char>(0x80));
  while (msg.size() % 64 != 56) msg.push_back(0);
  for (int i = 7; i >= 0; --i) msg.push_back(static_cast<char>((bits >> (i * 8)) & 0xFF));
  for (size_t off = 0; off < msg.size(); off += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      const auto* p = reinterpret_cast<const unsigned char*>(msg.data() + off + i * 4);
      w[i] = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      uint32_t f, k;
      if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
      else { f = b ^ c ^ d; k = 0xCA62C1D6; }
      const uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  std::string out;
  for (uint32_t v : h)
    for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<char>((v >> s) & 0xFF));
  return out;
}

std::string base64(const std::string& data) {
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  for (; i + 2 < data.size(); i += 3) {
    const uint32_t v = (uint8_t(data[i]) << 16) | (uint8_t(data[i + 1]) << 8) | uint8_t(data[i + 2]);
    out += tbl[v >> 18]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += tbl[v & 63];
  }
  if (i + 1 == data.size()) {
    const uint32_t v = uint8_t(data[i]) << 16;
    out += tbl[v >> 18]; out += tbl[(v >> 12) & 63]; out += "==";
  } else if (i + 2 == data.size()) {
    const uint32_t v = (uint8_t(data[i]) << 16) | (uint8_t(data[i + 1]) << 8);
    out += tbl[v >> 18]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += '=';
  }
  return out;
}

std::string webSocketAccept(const std::string& key) {
  return base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
}

std::string urlDecode(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      out.push_back(static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)));
      i += 2;
    } else if (s[i] == '+') {
      out.push_back(' ');
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

std::string HttpRequest::queryParam(const std::string& name) const {
  size_t pos = 0;
  while (pos < query.size()) {
    const size_t amp = query.find('&', pos);
    const std::string kv = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
    const size_t eq = kv.find('=');
    if (urlDecode(kv.substr(0, eq)) == name) return eq == std::string::npos ? "" : urlDecode(kv.substr(eq + 1));
    if (amp == std::string::npos) break;
    pos = amp + 1;
  }
  return {};
}

HttpResponse HttpResponse::error(int status, const std::string& message) {
  std::string escaped;
  for (char c : message) {
    if (c == '"' || c == '\\') escaped.push_back('\\');
    if (static_cast<unsigned char>(c) >= 0x20) escaped.push_back(c);
  }
  return json(status, "{\"error\":\"" + escaped + "\"}");
}

// ---- server ---------------------------------------------------------------------------

HttpServer::HttpServer() {
#ifdef _WIN32
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
}

HttpServer::~HttpServer() {
  close();
#ifdef _WIN32
  WSACleanup();
#endif
}

bool HttpServer::listen(const std::string& host, uint16_t port, std::string& error) {
  close();
  const SockT s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == static_cast<SockT>(kInvalid)) { error = "socket() failed"; return false; }
  int yes = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) { PL_CLOSESOCK(s); error = "bad host " + host; return false; }
  if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(s, 16) != 0) {
    PL_CLOSESOCK(s);
    error = "cannot listen on " + host + ":" + std::to_string(port) + " (port in use?)";
    return false;
  }
  setNonBlocking(s);
  listen_ = static_cast<uintptr_t>(s);
  return true;
}

void HttpServer::close() {
  for (auto& c : conns_) PL_CLOSESOCK(static_cast<SockT>(c.sock));
  conns_.clear();
  if (listen_ != kInvalid) PL_CLOSESOCK(static_cast<SockT>(listen_));
  listen_ = kInvalid;
}

size_t HttpServer::webSocketClients() const {
  return static_cast<size_t>(std::count_if(conns_.begin(), conns_.end(), [](const Conn& c) { return c.ws && !c.closing; }));
}

// Compares without stopping at the first difference, so timing says nothing about the token.
static bool sameSecret(const std::string& a, const std::string& b) {
  unsigned char diff = static_cast<unsigned char>(a.size() != b.size());
  for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ (i < b.size() ? b[i] : 0));
  return diff == 0;
}

bool HttpServer::authorized(const HttpRequest& req) const {
  if (token_.empty() || req.path.rfind("/api/", 0) != 0) return true;
  if (auto it = req.headers.find("authorization"); it != req.headers.end()) {
    const std::string& v = it->second;
    if (v.size() > 7 && lower(v.substr(0, 7)) == "bearer " && sameSecret(v.substr(7), token_)) return true;
  }
  return sameSecret(req.queryParam("token"), token_);
}

void HttpServer::send(uintptr_t client, const std::string& text) {
  for (auto& c : conns_)
    if (c.sock == client && c.ws && !c.closing && c.out.size() < (8u << 20)) c.out += frame(0x1, text);
}

std::vector<WsMessage> HttpServer::takeWebSocketMessages() {
  std::vector<WsMessage> out;
  out.swap(wsMessages_);
  return out;
}

std::string HttpServer::frame(uint8_t opcode, const std::string& payload) {
  std::string f;
  f.push_back(static_cast<char>(0x80 | opcode));
  const size_t n = payload.size();
  if (n < 126) {
    f.push_back(static_cast<char>(n));
  } else if (n < 65536) {
    f.push_back(126);
    f.push_back(static_cast<char>(n >> 8));
    f.push_back(static_cast<char>(n & 0xFF));
  } else {
    f.push_back(127);
    for (int i = 7; i >= 0; --i) f.push_back(static_cast<char>((static_cast<uint64_t>(n) >> (i * 8)) & 0xFF));
  }
  return f + payload;
}

void HttpServer::broadcast(const std::string& text) {
  const std::string f = frame(0x1, text);
  for (auto& c : conns_)
    if (c.ws && !c.closing && c.out.size() < (8u << 20)) c.out += f;  // drop for very slow clients
}

void HttpServer::handleHttp(Conn& c, const Handler& handler, const std::string& wsPath) {
  const size_t headerEnd = c.in.find("\r\n\r\n");
  if (headerEnd == std::string::npos) {
    if (c.in.size() > 64 * 1024) { c.out = "HTTP/1.1 431 Request Header Fields Too Large\r\nConnection: close\r\n\r\n"; c.closing = true; }
    return;
  }
  HttpRequest req;
  const std::string head = c.in.substr(0, headerEnd);
  const size_t lineEnd = head.find("\r\n");
  const std::string requestLine = head.substr(0, lineEnd);
  const size_t sp1 = requestLine.find(' '), sp2 = requestLine.rfind(' ');
  if (sp1 == std::string::npos || sp2 == sp1) { c.out = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n"; c.closing = true; return; }
  req.method = requestLine.substr(0, sp1);
  std::string target = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);
  const size_t q = target.find('?');
  req.path = urlDecode(target.substr(0, q));
  if (q != std::string::npos) req.query = target.substr(q + 1);
  size_t pos = lineEnd == std::string::npos ? head.size() : lineEnd + 2;
  while (pos < head.size()) {
    const size_t e = head.find("\r\n", pos);
    const std::string line = head.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
    const size_t colon = line.find(':');
    if (colon != std::string::npos) {
      std::string v = line.substr(colon + 1);
      v.erase(0, v.find_first_not_of(" \t"));
      req.headers[lower(line.substr(0, colon))] = v;
    }
    if (e == std::string::npos) break;
    pos = e + 2;
  }
  size_t length = 0;
  if (auto it = req.headers.find("content-length"); it != req.headers.end()) length = std::strtoul(it->second.c_str(), nullptr, 10);
  if (length > kMaxRequest) { c.out = "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\n\r\n"; c.closing = true; return; }
  if (c.in.size() < headerEnd + 4 + length) return;  // body not complete yet
  req.body = c.in.substr(headerEnd + 4, length);
  c.in.erase(0, headerEnd + 4 + length);

  if (req.method != "OPTIONS" && !authorized(req)) {
    const std::string body = R"({"error":"this Palantir needs an access token: send 'Authorization: Bearer <token>' or add ?token=<token>"})";
    c.out += "HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
             "\r\nWWW-Authenticate: Bearer\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + body;
    c.closing = true;
    return;
  }

  // WebSocket upgrade.
  auto upgrade = req.headers.find("upgrade");
  if (req.path == wsPath && upgrade != req.headers.end() && lower(upgrade->second) == "websocket") {
    const std::string key = req.headers.count("sec-websocket-key") ? req.headers["sec-websocket-key"] : "";
    c.out += "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
             webSocketAccept(key) + "\r\n\r\n";
    c.ws = true;
    return;
  }

  HttpResponse res;
  if (req.method == "OPTIONS") {
    res = {204, "text/plain", "", {}};
  } else {
    try {
      res = handler(req);
    } catch (const std::exception& e) {
      res = HttpResponse::error(500, e.what());
    }
  }
  std::string out = "HTTP/1.1 " + std::to_string(res.status) + " " + reason(res.status) + "\r\n";
  out += "Content-Type: " + res.contentType + "\r\nContent-Length: " + std::to_string(res.body.size()) + "\r\n";
  out += "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n";
  out += "Access-Control-Allow-Headers: Content-Type, Authorization\r\nCache-Control: no-store\r\nConnection: close\r\n";
  for (auto& [k, v] : res.headers) out += k + ": " + v + "\r\n";
  out += "\r\n" + res.body;
  c.out += out;
  c.closing = true;
}

void HttpServer::handleWebSocket(Conn& c) {
  while (c.in.size() >= 2) {
    const uint8_t b0 = static_cast<uint8_t>(c.in[0]), b1 = static_cast<uint8_t>(c.in[1]);
    const uint8_t opcode = b0 & 0x0F;
    const bool masked = (b1 & 0x80) != 0;
    uint64_t len = b1 & 0x7F;
    size_t pos = 2;
    if (len == 126) {
      if (c.in.size() < 4) return;
      len = (uint8_t(c.in[2]) << 8) | uint8_t(c.in[3]);
      pos = 4;
    } else if (len == 127) {
      if (c.in.size() < 10) return;
      len = 0;
      for (int i = 0; i < 8; ++i) len = (len << 8) | uint8_t(c.in[2 + i]);
      pos = 10;
    }
    if (len > kMaxRequest) { c.closing = true; return; }
    const size_t need = pos + (masked ? 4 : 0) + static_cast<size_t>(len);
    if (c.in.size() < need) return;
    std::string payload = c.in.substr(pos + (masked ? 4 : 0), static_cast<size_t>(len));
    if (masked)
      for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= c.in[pos + (i % 4)];
    c.in.erase(0, need);
    if (opcode == 0x1) wsMessages_.push_back({c.sock, std::move(payload)});
    else if (opcode == 0x8) { c.out += frame(0x8, ""); c.closing = true; return; }
    else if (opcode == 0x9) c.out += frame(0xA, payload);  // ping -> pong
  }
}

void HttpServer::poll(const Handler& handler, const std::string& wsPath) {
  if (listen_ == kInvalid) return;
  // Accept new connections.
  for (;;) {
    const SockT s = ::accept(static_cast<SockT>(listen_), nullptr, nullptr);
    if (s == static_cast<SockT>(kInvalid)) break;
    setNonBlocking(s);
    conns_.push_back({static_cast<uintptr_t>(s), {}, {}, false, false});
  }
  char buf[64 * 1024];
  for (auto& c : conns_) {
    // Read whatever is available.
    for (;;) {
      const int n = static_cast<int>(::recv(static_cast<SockT>(c.sock), buf, sizeof buf, 0));
      if (n > 0) {
        c.in.append(buf, static_cast<size_t>(n));
        if (c.in.size() > kMaxRequest + 65536) { c.closing = true; c.out.clear(); break; }
        continue;
      }
      if (n == 0 || !wouldBlock()) { c.closing = true; if (!c.ws) c.out.clear(); }  // peer closed or reset
      break;
    }
    if (!c.closing || !c.out.empty()) {
      if (c.ws) handleWebSocket(c);
      else if (!c.closing) handleHttp(c, handler, wsPath);
    }
    // Write pending output.
    while (!c.out.empty()) {
      const int n = static_cast<int>(::send(static_cast<SockT>(c.sock), c.out.data(), static_cast<int>(c.out.size()), 0));
      if (n <= 0) {
        if (!wouldBlock()) { c.out.clear(); c.closing = true; }
        break;
      }
      c.out.erase(0, static_cast<size_t>(n));
    }
  }
  // Drop finished connections.
  for (auto it = conns_.begin(); it != conns_.end();) {
    if (it->closing && it->out.empty()) {
      PL_CLOSESOCK(static_cast<SockT>(it->sock));
      it = conns_.erase(it);
    } else {
      ++it;
    }
  }
}

}  // namespace palantir::api
