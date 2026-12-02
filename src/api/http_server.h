// Small single-threaded HTTP/1.1 + WebSocket server, polled from the main
// loop (non-blocking sockets + select with zero timeout). Handlers therefore
// run on the same thread as the UI and the engine: no locking needed.
// Every plain HTTP response closes its connection; WebSocket connections stay
// open and receive broadcast() text frames.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace palantir::api {

struct HttpRequest {
  std::string method, path, query;
  std::map<std::string, std::string> headers;  // lower-case names
  std::string body;
  std::string queryParam(const std::string& name) const;
};

struct HttpResponse {
  int status = 200;
  std::string contentType = "application/json";
  std::string body;
  std::vector<std::pair<std::string, std::string>> headers;
  static HttpResponse json(int status, std::string body) { return {status, "application/json", std::move(body), {}}; }
  static HttpResponse error(int status, const std::string& message);
};

// A text message from one WebSocket client; reply with HttpServer::send(client, ...).
struct WsMessage {
  uintptr_t client;
  std::string text;
};

class HttpServer {
 public:
  using Handler = std::function<HttpResponse(const HttpRequest&)>;
  HttpServer();
  ~HttpServer();
  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  bool listen(const std::string& host, uint16_t port, std::string& error);
  void close();
  bool listening() const { return listen_ != kInvalid; }

  // Accepts, reads, dispatches complete requests to `handler`, flushes writes.
  // `wsPath`: requests to this path with "Upgrade: websocket" become WebSocket clients.
  void poll(const Handler& handler, const std::string& wsPath);
  void broadcast(const std::string& text);
  size_t webSocketClients() const;
  // Text messages received from WebSocket clients (drained by the caller).
  std::vector<WsMessage> takeWebSocketMessages();
  // Sends a text frame to one WebSocket client (ignored if it has gone).
  void send(uintptr_t client, const std::string& text);

  // Access token: when set, requests under /api/ (including the WebSocket) need
  // "Authorization: Bearer <token>" or "?token=<token>"; others get 401.
  // Static files (the web remote page) are served without it.
  void setAccessToken(std::string token) { token_ = std::move(token); }
  bool authorized(const HttpRequest& req) const;

 private:
  static constexpr uintptr_t kInvalid = ~uintptr_t(0);
  struct Conn {
    uintptr_t sock;
    std::string in, out;
    bool ws = false, closing = false;
  };
  void handleHttp(Conn& c, const Handler& handler, const std::string& wsPath);
  void handleWebSocket(Conn& c);
  static std::string frame(uint8_t opcode, const std::string& payload);

  uintptr_t listen_ = kInvalid;
  std::vector<Conn> conns_;
  std::vector<WsMessage> wsMessages_;
  std::string token_;
};

// Utilities (exposed for tests).
std::string sha1(const std::string& data);  // 20 raw bytes
std::string base64(const std::string& data);
std::string webSocketAccept(const std::string& key);
std::string urlDecode(const std::string& s);

}  // namespace palantir::api
