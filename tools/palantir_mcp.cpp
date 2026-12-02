// palantir-mcp — Model Context Protocol server (stdio, JSON-RPC 2.0) that lets
// AI assistants control a running Palantir through its REST API.
//
//   palantir-mcp [--port 8080] [--host 127.0.0.1] [--token TOKEN]   (or set PALANTIR_API_TOKEN)
//
// Register it in an MCP client as a stdio server whose command is this exe.
// Every tool maps to one or two REST calls; see src/api/rest_api.cpp.
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
using SOCKET = int;
#endif

#include "api/http_server.h"  // base64

using nlohmann::json;

namespace {

std::string g_host = "127.0.0.1";
int g_port = 8080;
std::string g_token;  // --token, or PALANTIR_API_TOKEN

struct HttpResult {
  int status = 0;
  std::string contentType, body;
};

// Minimal blocking HTTP/1.1 client; the server closes after each response.
HttpResult http(const std::string& method, const std::string& path, const std::string& body = "") {
  HttpResult r;
  SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(g_port));
  inet_pton(AF_INET, g_host.c_str(), &addr.sin_addr);
  if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
    closesocket(s);
    r.body = "Palantir is not reachable at " + g_host + ":" + std::to_string(g_port) +
             ". Start Palantir (its API is on by default) or pass --port.";
    return r;
  }
  std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + g_host + "\r\nConnection: close\r\n";
  if (!g_token.empty()) req += "Authorization: Bearer " + g_token + "\r\n";
  if (!body.empty()) req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
  req += "\r\n" + body;
  ::send(s, req.data(), static_cast<int>(req.size()), 0);
  std::string resp;
  char buf[65536];
  for (;;) {
    const int n = static_cast<int>(::recv(s, buf, sizeof buf, 0));
    if (n <= 0) break;
    resp.append(buf, static_cast<size_t>(n));
  }
  closesocket(s);
  const size_t he = resp.find("\r\n\r\n");
  if (resp.size() < 12 || he == std::string::npos) { r.body = "bad response from Palantir"; return r; }
  r.status = std::atoi(resp.substr(9, 3).c_str());
  const std::string head = resp.substr(0, he);
  const size_t ct = head.find("Content-Type: ");
  if (ct != std::string::npos) r.contentType = head.substr(ct + 14, head.find("\r\n", ct) - ct - 14);
  r.body = resp.substr(he + 4);
  return r;
}

json textResult(const HttpResult& r) {
  const bool ok = r.status >= 200 && r.status < 300;
  return {{"content", json::array({{{"type", "text"}, {"text", r.body}}})}, {"isError", !ok}};
}

json schema(json props, std::vector<std::string> required = {}) {
  return {{"type", "object"}, {"properties", std::move(props)}, {"required", required}};
}
json integer(const char* d) { return {{"type", "integer"}, {"minimum", 1}, {"description", d}}; }
json str(const char* d) { return {{"type", "string"}, {"description", d}}; }
json num(const char* d) { return {{"type", "number"}, {"description", d}}; }

json toolList() {
  return json::array({
      {{"name", "get_state"}, {"description", "Get the whole composition: layers, columns, clips (which is playing), effects, every parameter with its path and value, and tempo."}, {"inputSchema", schema(json::object())}},
      {{"name", "list_library"}, {"description", "List available generators, effects (ISF and FFGL), movies and live Spout senders, with file paths to use in other tools."}, {"inputSchema", schema(json::object())}},
      {{"name", "trigger_clip"}, {"description", "Play the clip at a layer and column (1-based)."}, {"inputSchema", schema({{"layer", integer("Layer number, 1 = bottom")}, {"column", integer("Column number")}}, {"layer", "column"})}},
      {{"name", "trigger_column"}, {"description", "Play every clip in a column."}, {"inputSchema", schema({{"column", integer("Column number")}}, {"column"})}},
      {{"name", "stop_layer"}, {"description", "Stop a layer."}, {"inputSchema", schema({{"layer", integer("Layer number")}}, {"layer"})}},
      {{"name", "stop_all"}, {"description", "Stop every layer."}, {"inputSchema", schema(json::object())}},
      {{"name", "assign_clip"}, {"description", "Put a generator (.fs), movie (.mov) or Spout sender into a cell."}, {"inputSchema", schema({{"layer", integer("Layer number")}, {"column", integer("Column number")}, {"path", str("File path, or the sender name for spout")}, {"kind", {{"type", "string"}, {"enum", {"generator", "movie", "spout"}}}}}, {"layer", "column", "path"})}},
      {{"name", "remove_clip"}, {"description", "Empty a cell."}, {"inputSchema", schema({{"layer", integer("Layer number")}, {"column", integer("Column number")}}, {"layer", "column"})}},
      {{"name", "add_layer"}, {"description", "Add a layer on top."}, {"inputSchema", schema(json::object())}},
      {{"name", "add_column"}, {"description", "Add a column."}, {"inputSchema", schema(json::object())}},
      {{"name", "set_layer"}, {"description", "Change a layer's blend mode, bypass, crossfade time or autopilot."}, {"inputSchema", schema({{"layer", integer("Layer number")}, {"blend", {{"type", "string"}, {"enum", {"normal", "add", "screen", "multiply", "overlay", "difference", "lighten", "darken", "subtract"}}}}, {"bypassed", {{"type", "boolean"}}}, {"transition", num("Crossfade seconds, 0 = cut")}, {"autopilot", {{"type", "object"}, {"description", "{mode: off|next|random, amount: number, unit: beats|seconds}"}}}}, {"layer"})}},
      {{"name", "set_param"}, {"description", "Set a parameter by its path (from get_state), either as an absolute value or normalized 0..1."}, {"inputSchema", schema({{"path", str("e.g. layers/1/opacity or composition/effects/1/amount")}, {"value", {{"description", "number, boolean, or [r,g,b,a] / [x,y]"}}}, {"normalized", num("0..1 across the parameter's range")}}, {"path"})}},
      {{"name", "modulate_param"}, {"description", "Make a parameter move: manual, timeline (seconds), bpm (beats) or audio (band)."}, {"inputSchema", schema({{"path", str("Parameter path")}, {"kind", {{"type", "string"}, {"enum", {"manual", "timeline", "bpm", "audio"}}}}, {"shape", {{"type", "string"}, {"enum", {"ramp-up", "ramp-down", "triangle", "sine", "square", "pulse"}}}}, {"beats", num("Period in beats (bpm)")}, {"seconds", num("Period in seconds (timeline)")}, {"band", {{"type", "string"}, {"enum", {"bass", "low-mid", "mid", "high", "level"}}}}, {"gain", num("Audio gain")}, {"threshold", num("Audio threshold 0..1")}, {"from", num("Output range start")}, {"to", num("Output range end")}}, {"path", "kind"})}},
      {{"name", "add_effect"}, {"description", "Add an ISF (.fs) or FFGL (.dll) effect to the composition, a layer or a clip. Returns the effect id."}, {"inputSchema", schema({{"target", str("composition | layers/N | layers/N/clips/M")}, {"path", str("Effect file path from list_library")}}, {"target", "path"})}},
      {{"name", "remove_effect"}, {"description", "Remove an effect by id."}, {"inputSchema", schema({{"id", {{"type", "integer"}}}}, {"id"})}},
      {{"name", "set_tempo"}, {"description", "Set the BPM."}, {"inputSchema", schema({{"bpm", num("Beats per minute")}}, {"bpm"})}},
      {{"name", "undo"}, {"description", "Undo the last edit."}, {"inputSchema", schema(json::object())}},
      {{"name", "save_composition"}, {"description", "Save the composition (to the current file if no path)."}, {"inputSchema", schema({{"path", str("Optional .palantir path")}})}},
      {{"name", "open_composition"}, {"description", "Open a .palantir composition file."}, {"inputSchema", schema({{"path", str(".palantir path")}}, {"path"})}},
      {{"name", "get_snapshot"}, {"description", "Get a JPEG snapshot of the current output to see what is on screen."}, {"inputSchema", schema({{"width", {{"type", "integer"}, {"description", "Pixel width, default 640"}}}})}},
  });
}

json callTool(const std::string& name, const json& a) {
  auto i = [&](const char* k) { return std::to_string(a.at(k).get<int>()); };
  if (name == "get_state") return textResult(http("GET", "/api/v1/composition"));
  if (name == "list_library") return textResult(http("GET", "/api/v1/library"));
  if (name == "trigger_clip") return textResult(http("POST", "/api/v1/layers/" + i("layer") + "/clips/" + i("column") + "/trigger"));
  if (name == "trigger_column") return textResult(http("POST", "/api/v1/columns/" + i("column") + "/trigger"));
  if (name == "stop_layer") return textResult(http("POST", "/api/v1/layers/" + i("layer") + "/clear"));
  if (name == "stop_all") return textResult(http("POST", "/api/v1/clear"));
  if (name == "assign_clip") {
    json b = {{"path", a.at("path")}};
    if (a.contains("kind")) b["kind"] = a["kind"];
    return textResult(http("PUT", "/api/v1/layers/" + i("layer") + "/clips/" + i("column"), b.dump()));
  }
  if (name == "remove_clip") return textResult(http("DELETE", "/api/v1/layers/" + i("layer") + "/clips/" + i("column")));
  if (name == "add_layer") return textResult(http("POST", "/api/v1/layers"));
  if (name == "add_column") return textResult(http("POST", "/api/v1/columns"));
  if (name == "set_layer") {
    json b = a;
    b.erase("layer");
    return textResult(http("PUT", "/api/v1/layers/" + i("layer"), b.dump()));
  }
  if (name == "set_param") {
    json b = a;
    b.erase("path");
    return textResult(http("PUT", "/api/v1/params/" + a.at("path").get<std::string>(), b.dump()));
  }
  if (name == "modulate_param") {
    json b = a;
    b.erase("path");
    return textResult(http("PUT", "/api/v1/params/" + a.at("path").get<std::string>() + "/phase", b.dump()));
  }
  if (name == "add_effect") return textResult(http("POST", "/api/v1/effects", json{{"target", a.at("target")}, {"path", a.at("path")}}.dump()));
  if (name == "remove_effect") return textResult(http("DELETE", "/api/v1/effects/" + std::to_string(a.at("id").get<long long>())));
  if (name == "set_tempo") return textResult(http("PUT", "/api/v1/tempo", json{{"bpm", a.at("bpm")}}.dump()));
  if (name == "undo") return textResult(http("POST", "/api/v1/undo"));
  if (name == "save_composition") return textResult(http("POST", "/api/v1/composition/save", json{{"path", a.value("path", "")}}.dump()));
  if (name == "open_composition") return textResult(http("POST", "/api/v1/composition/open", json{{"path", a.at("path")}}.dump()));
  if (name == "get_snapshot") {
    const int w = a.value("width", 640);
    HttpResult r = http("GET", "/api/v1/output.jpg?width=" + std::to_string(w));
    if (r.status != 200) return textResult(r);
    return {{"content", json::array({{{"type", "image"}, {"data", palantir::api::base64(r.body)}, {"mimeType", "image/jpeg"}}})},
            {"isError", false}};
  }
  return {{"content", json::array({{{"type", "text"}, {"text", "unknown tool " + name}}})}, {"isError", true}};
}

}  // namespace

int main(int argc, char** argv) {
  for (int k = 1; k < argc; ++k) {
    const std::string s = argv[k];
    if (s == "--port" && k + 1 < argc) g_port = std::atoi(argv[++k]);
    else if (s == "--host" && k + 1 < argc) g_host = argv[++k];
    else if (s == "--token" && k + 1 < argc) g_token = argv[++k];
  }
  if (g_token.empty())
    if (const char* env = std::getenv("PALANTIR_API_TOKEN")) g_token = env;
#ifdef _WIN32
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) continue;
    json req;
    try { req = json::parse(line); } catch (...) {
      std::cout << json{{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", {{"code", -32700}, {"message", "parse error"}}}}.dump() << "\n" << std::flush;
      continue;
    }
    if (!req.contains("id")) continue;  // notification (e.g. notifications/initialized)
    const std::string method = req.value("method", "");
    json res = {{"jsonrpc", "2.0"}, {"id", req["id"]}};
    if (method == "initialize") {
      const std::string version = req.contains("params") ? req["params"].value("protocolVersion", "2025-06-18") : "2025-06-18";
      res["result"] = {{"protocolVersion", version},
                       {"capabilities", {{"tools", json::object()}}},
                       {"serverInfo", {{"name", "palantir"}, {"version", "0.5.0"}}},
                       {"instructions", "Controls a running Palantir VJ app. Call get_state first: it lists layers, clips and every parameter path."}};
    } else if (method == "tools/list") {
      res["result"] = {{"tools", toolList()}};
    } else if (method == "tools/call") {
      const json& p = req["params"];
      try {
        res["result"] = callTool(p.value("name", ""), p.value("arguments", json::object()));
      } catch (const std::exception& e) {
        res["result"] = {{"content", json::array({{{"type", "text"}, {"text", std::string("bad arguments: ") + e.what()}}})}, {"isError", true}};
      }
    } else if (method == "ping") {
      res["result"] = json::object();
    } else {
      res["error"] = {{"code", -32601}, {"message", "method not found: " + method}};
    }
    std::cout << res.dump() << "\n" << std::flush;
  }
  return 0;
}
