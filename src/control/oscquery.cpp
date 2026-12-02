#include "control/oscquery.h"

#include <algorithm>

#include <nlohmann/json.hpp>

#include "core/paths.h"

#ifdef _WIN32
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00  // DnsServiceRegister: Windows 10 1809+
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windns.h>
#endif

namespace palantir::control {

using nlohmann::json;
using namespace palantir::core;

namespace {

constexpr int kRead = 1, kWrite = 2;

// Adds a leaf at "/a/b/c", creating the containers on the way.
void insert(json& root, const std::string& fullPath, json leaf) {
  json* node = &root;
  std::string at;
  size_t start = 1;
  while (start <= fullPath.size()) {
    const size_t slash = fullPath.find('/', start);
    const std::string part = fullPath.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    at += "/" + part;
    json& contents = (*node)["CONTENTS"];
    if (!contents.contains(part)) contents[part] = {{"FULL_PATH", at}};
    node = &contents[part];
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  for (auto& [k, v] : leaf.items()) (*node)[k] = v;
}

json action(const std::string& description) {  // write-only "do it" address
  return {{"TYPE", "i"}, {"ACCESS", kWrite}, {"DESCRIPTION", description}};
}

json buildTree(const Engine& engine) {
  const Composition& comp = engine.composition();
  json root = {{"FULL_PATH", "/"}, {"DESCRIPTION", "Palantir"}, {"CONTENTS", json::object()}};
  const std::string p = "/palantir/";
  for (const auto& r : listParams(comp)) {
    const Param& par = *r.param;
    if (par.type != ParamType::Float && par.type != ParamType::Int && par.type != ParamType::Bool) continue;
    const float range = par.max - par.min;
    const float norm = range != 0.f ? std::clamp((par.value[0] - par.min) / range, 0.f, 1.f) : 0.f;
    insert(root, p + r.path,
           {{"TYPE", "f"}, {"ACCESS", kRead | kWrite}, {"VALUE", {norm}}, {"RANGE", {{{"MIN", 0.0}, {"MAX", 1.0}}}},
            {"DESCRIPTION", (par.label.empty() ? par.name : par.label) + " (0..1)"}});
  }
  for (size_t l = 0; l < comp.layers.size(); ++l) {
    const std::string L = std::to_string(l + 1);
    insert(root, p + "layers/" + L + "/clear", action("Stop layer " + L));
    for (size_t c = 0; c < comp.layers[l].clips.size(); ++c)
      if (const auto& clip = comp.layers[l].clips[c]) {
        const std::string C = std::to_string(c + 1);
        insert(root, p + "layers/" + L + "/clips/" + C + "/connect", action("Play " + clip->name));
        insert(root, p + "layers/" + L + "/clips/" + C + "/connected",
               {{"TYPE", "i"}, {"ACCESS", kRead}, {"VALUE", {comp.layers[l].activeColumn == static_cast<int>(c) ? 1 : 0}},
                {"RANGE", {{{"MIN", 0}, {"MAX", 1}}}}, {"DESCRIPTION", "1 while " + clip->name + " plays"}});
      }
  }
  for (size_t c = 0; c < comp.columns.size(); ++c)
    insert(root, p + "columns/" + std::to_string(c + 1) + "/connect", action("Trigger column " + std::to_string(c + 1)));
  for (size_t d = 0; d < comp.decks.size(); ++d)
    insert(root, p + "decks/" + std::to_string(d + 1) + "/select", action("Switch to deck " + std::to_string(d + 1)));
  insert(root, p + "clear", action("Stop all layers"));
  insert(root, p + "next", action("Next column"));
  insert(root, p + "prev", action("Previous column"));
  insert(root, p + "tempo/tap", action("Tap tempo"));
  insert(root, p + "tempo/resync", action("Restart the bar"));
  insert(root, p + "tempo/bpm", {{"TYPE", "f"}, {"ACCESS", kRead | kWrite}, {"VALUE", {engine.clock().bpm()}},
                                 {"RANGE", {{{"MIN", 20.0}, {"MAX", 400.0}}}}, {"DESCRIPTION", "Tempo in BPM"}});
  insert(root, p + "tempo/beat", {{"TYPE", "i"}, {"ACCESS", kRead}, {"VALUE", {static_cast<int>(engine.beats()) & 3}},
                                  {"RANGE", {{{"MIN", 0}, {"MAX", 3}}}}, {"DESCRIPTION", "Beat in the bar"}});
  return root;
}

}  // namespace

OscQueryReply oscQuery(const Engine& engine, const std::string& path, const std::string& query, int oscPort) {
  if (query == "HOST_INFO") {
    const json info = {{"NAME", "Palantir"},
                       {"OSC_PORT", oscPort},
                       {"OSC_TRANSPORT", "UDP"},
                       {"EXTENSIONS",
                        {{"ACCESS", true}, {"VALUE", true}, {"RANGE", true}, {"DESCRIPTION", true}, {"TYPE", true},
                         {"CLIPMODE", false}, {"LISTEN", false}, {"PATH_CHANGED", false}}}};
    return {200, info.dump()};
  }
  const json root = buildTree(engine);
  const json* node = &root;
  if (path != "/" && !path.empty()) {
    size_t start = 1;
    std::string trimmed = path;
    while (trimmed.size() > 1 && trimmed.back() == '/') trimmed.pop_back();
    while (start <= trimmed.size()) {
      const size_t slash = trimmed.find('/', start);
      const std::string part = trimmed.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
      if (!node->contains("CONTENTS") || !(*node)["CONTENTS"].contains(part)) return {404, R"({"error":"no such OSC address"})"};
      node = &(*node)["CONTENTS"][part];
      if (slash == std::string::npos) break;
      start = slash + 1;
    }
  }
  if (query.empty()) return {200, node->dump()};
  // A single attribute, e.g. ?VALUE.
  static const char* kAttrs[] = {"VALUE", "TYPE", "RANGE", "ACCESS", "DESCRIPTION", "FULL_PATH", "CONTENTS"};
  if (std::find(std::begin(kAttrs), std::end(kAttrs), query) == std::end(kAttrs)) return {400, R"({"error":"unknown attribute"})"};
  if (!node->contains(query)) return {204, ""};
  return {200, json{{query, (*node)[query]}}.dump()};
}

// --- DNS-SD ---

#ifdef _WIN32
namespace {
std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
void WINAPI registered(DWORD, PVOID, PDNS_SERVICE_INSTANCE instance) {
  if (instance) DnsServiceFreeInstance(instance);
}
}  // namespace

struct DnsSdAdvert::Impl {
  struct Service {
    PDNS_SERVICE_INSTANCE instance = nullptr;
    DNS_SERVICE_REGISTER_REQUEST req{};
  };
  std::vector<std::unique_ptr<Service>> services;
};

DnsSdAdvert::DnsSdAdvert() : impl_(std::make_unique<Impl>()) {}
DnsSdAdvert::~DnsSdAdvert() { stop(); }
bool DnsSdAdvert::running() const { return !impl_->services.empty(); }

bool DnsSdAdvert::start(const std::string& instance, int httpPort, int oscPort, std::string& error) {
  stop();
  wchar_t host[256] = {};
  DWORD size = 256;
  if (!GetComputerNameExW(ComputerNameDnsHostname, host, &size)) { error = "no host name"; return false; }
  const std::wstring hostName = std::wstring(host) + L".local";
  const std::pair<const wchar_t*, int> kinds[] = {{L"._oscjson._tcp.local", httpPort}, {L"._osc._udp.local", oscPort}};
  for (auto& [type, port] : kinds) {
    auto s = std::make_unique<Impl::Service>();
    const std::wstring name = widen(instance) + type;
    s->instance = DnsServiceConstructInstance(name.c_str(), hostName.c_str(), nullptr, nullptr, static_cast<WORD>(port), 0, 0, 0, nullptr, nullptr);
    if (!s->instance) { error = "DnsServiceConstructInstance failed"; stop(); return false; }
    s->req.Version = DNS_QUERY_REQUEST_VERSION1;
    s->req.InterfaceIndex = 0;
    s->req.pServiceInstance = s->instance;
    s->req.pRegisterCompletionCallback = registered;
    s->req.pQueryContext = nullptr;
    s->req.unicastEnabled = FALSE;
    const DWORD rc = DnsServiceRegister(&s->req, nullptr);
    if (rc != DNS_REQUEST_PENDING) { error = "DnsServiceRegister failed (" + std::to_string(rc) + ")"; DnsServiceFreeInstance(s->instance); stop(); return false; }
    impl_->services.push_back(std::move(s));
  }
  return true;
}

void DnsSdAdvert::stop() {
  for (auto& s : impl_->services) {
    s->req.pRegisterCompletionCallback = registered;
    DnsServiceDeRegister(&s->req, nullptr);
    // s->instance is not freed: deregistration completes asynchronously and may still read it.
    s.release();  // likewise the request; a few hundred bytes per stop
  }
  impl_->services.clear();
}
#else
struct DnsSdAdvert::Impl {};
DnsSdAdvert::DnsSdAdvert() : impl_(std::make_unique<Impl>()) {}
DnsSdAdvert::~DnsSdAdvert() = default;
bool DnsSdAdvert::start(const std::string&, int, int, std::string& error) { error = "DNS-SD is only built on Windows"; return false; }
void DnsSdAdvert::stop() {}
bool DnsSdAdvert::running() const { return false; }
#endif

}  // namespace palantir::control
