// Palantir REST API (v1). Routes are dispatched on the main thread and apply
// Commands to the engine directly, so a request's response reflects whether
// the change was accepted. See openApiJson() for the full contract, served at
// GET /api/v1/openapi.json. Indices in URLs are 1-based, like the UI.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "api/http_server.h"
#include "control/artnet.h"
#include "core/engine.h"

namespace palantir::api {

struct LibraryItem {
  std::string kind;  // generator | effect | movie | ffgl | spout
  std::string name, path;
};

struct ApiContext {
  core::Engine* engine = nullptr;
  std::function<bool(const core::Command&)> apply;    // engine.apply on the main thread
  std::function<bool()> undo, redo;
  std::function<std::string(int maxWidth)> outputJpeg;  // empty if unavailable
  std::function<std::string(int layer, int column)> thumbnailPng;
  std::function<std::vector<LibraryItem>()> library;
  std::function<bool(const std::string& path, std::string& error)> openComposition, saveComposition;
  std::function<std::string()> currentFile;
  std::function<std::string()> timecodeNow;  // "HH:MM:SS:FF", empty when not locked
  std::function<int()> timecodeFps;
  std::function<void(bool)> setLink;          // Ableton Link on/off
  std::function<int()> linkPeers;             // -1 when Link is off
  std::function<core::ModContext()> modContext;  // this frame's modulation inputs (for live param values)
  std::function<void(bool)> setArtnetDiscovery;             // Art-Net discovery on/off (polls at once when turned on)
  std::function<std::vector<control::ArtNode>()> artnetNodes;
  std::function<bool()> artnetRunning;
  std::filesystem::path webRoot;  // static files for the web remote ("/")
  double fps = 0;
};

HttpResponse handleRequest(const HttpRequest& req, ApiContext& ctx);
// A request sent over the WebSocket: {"id":1,"method":"PUT","path":"layers/1","body":{...}}
// (path relative to /api/v1/ or absolute). Returns {"type":"response","id":1,"status":200,"body":...}.
std::string handleWebSocketRequest(const std::string& text, ApiContext& ctx);

// Full composition state (also pushed over the WebSocket).
std::string stateJson(const core::Engine& engine, const std::string& currentFile);
std::string openApiJson();

}  // namespace palantir::api
