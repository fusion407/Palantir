// M5: HTTP/WebSocket utilities and REST routes (dispatched without a socket).
#include <nlohmann/json.hpp>

#include "api/http_server.h"
#include "api/rest_api.h"
#include "core/engine.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
using nlohmann::json;

namespace {

struct Fixture {
  Engine engine{makeDefaultComposition(2, 3)};
  api::ApiContext ctx;
  Fixture() {
    for (int c = 0; c < 3; ++c) engine.apply(cmd::AssignClip{0, c, {SourceKind::Generator, "g.fs"}, "clip" + std::to_string(c + 1)});
    ctx.engine = &engine;
    ctx.apply = [this](const Command& c) { return engine.apply(c); };
    ctx.undo = [this] { return engine.undo(); };
    ctx.redo = [this] { return engine.redo(); };
  }
  api::HttpResponse call(const std::string& method, const std::string& target, const std::string& body = "") {
    api::HttpRequest r;
    r.method = method;
    const auto q = target.find('?');
    r.path = target.substr(0, q);
    if (q != std::string::npos) r.query = target.substr(q + 1);
    r.body = body;
    return api::handleRequest(r, ctx);
  }
};

}  // namespace

TEST(sha1_base64_and_websocket_accept_match_rfc) {
  CHECK(api::base64(api::sha1("abc")) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");
  CHECK(api::base64("") == "" && api::base64("f") == "Zg==" && api::base64("fo") == "Zm8=" && api::base64("foo") == "Zm9v");
  // RFC 6455 section 1.3 example.
  CHECK(api::webSocketAccept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
  CHECK(api::urlDecode("a%20b+c%2Fd") == "a b c/d");
  api::HttpRequest r;
  r.query = "width=320&name=x%20y";
  CHECK(r.queryParam("width") == "320" && r.queryParam("name") == "x y" && r.queryParam("nope").empty());
}

TEST(rest_composition_state_and_trigger) {
  Fixture f;
  auto res = f.call("GET", "/api/v1/composition");
  CHECK(res.status == 200);
  const json s = json::parse(res.body);
  CHECK(s["layers"].size() == 2 && s["columns"].size() == 3);
  CHECK(s["layers"][0]["clips"][1]["name"] == "clip2");
  CHECK(s["layers"][0]["opacity"]["path"] == "layers/1/opacity");
  CHECK(f.call("POST", "/api/v1/layers/1/clips/2/trigger").status == 200);
  CHECK(f.engine.composition().layers[0].activeColumn == 1);
  CHECK(f.call("POST", "/api/v1/layers/2/clips/2/trigger").status == 404);  // empty cell
  CHECK(f.call("POST", "/api/v1/columns/3/trigger").status == 200);
  CHECK(f.engine.composition().layers[0].activeColumn == 2);
  CHECK(f.call("POST", "/api/v1/columns/9/trigger").status == 404);
  CHECK(f.call("POST", "/api/v1/clear").status == 200);
  CHECK(f.engine.composition().layers[0].activeColumn == -1);
}

TEST(rest_params_set_and_modulate) {
  Fixture f;
  auto res = f.call("PUT", "/api/v1/params/layers/1/opacity", R"({"normalized":0.25})");
  CHECK(res.status == 200 && std::abs(f.engine.composition().layers[0].opacity.value[0] - 0.25f) < 1e-4f);
  CHECK(json::parse(res.body)["value"].get<float>() > 0.24f);
  res = f.call("PUT", "/api/v1/params/composition/master/phase", R"({"kind":"bpm","shape":"pulse","beats":2,"from":0.2,"to":1})");
  CHECK(res.status == 200);
  const auto& ph = f.engine.composition().master.phase;
  CHECK(ph.kind == PhaseKind::Bpm && ph.shape == Shape::Pulse && ph.beats == 2.f);
  CHECK(f.call("PUT", "/api/v1/params/composition/master/phase", R"({"kind":"wobble"})").status == 400);
  CHECK(f.call("PUT", "/api/v1/params/nope/x", R"({"value":1})").status == 404);
  CHECK(f.call("PUT", "/api/v1/params/layers/1/opacity", "{not json").status == 400);
  CHECK(json::parse(f.call("GET", "/api/v1/params").body).size() >= 5);
  CHECK(f.call("POST", "/api/v1/undo").status == 200);
}

TEST(rest_layers_tempo_and_errors) {
  Fixture f;
  CHECK(f.call("PUT", "/api/v1/layers/2", R"({"blend":"screen","transition":0.5,"autopilot":{"mode":"next","amount":4}})").status == 200);
  const auto& l = f.engine.composition().layers[1];
  CHECK(l.blend == BlendMode::Screen && l.transitionSeconds == 0.5f && l.autopilot.mode == AutopilotMode::Next);
  CHECK(f.call("PUT", "/api/v1/layers/2", R"({"blend":"sparkle"})").status == 400);
  CHECK(f.call("PUT", "/api/v1/tempo", R"({"bpm":140})").status == 200 && std::abs(f.engine.clock().bpm() - 140) < 1e-6);
  CHECK(f.call("POST", "/api/v1/layers").status == 201 && f.engine.composition().layers.size() == 3);
  CHECK(f.call("PUT", "/api/v1/layers/3/clips/1", R"({"path":"C:/x/y.mov"})").status == 201);
  CHECK(f.engine.composition().clipAt(2, 0)->source.kind == SourceKind::Movie);
  CHECK(f.call("DELETE", "/api/v1/layers/3/clips/1").status == 200);
  CHECK(f.call("GET", "/api/v1/nothing/here").status == 404);
  CHECK(f.call("POST", "/api/v1/effects", R"({"target":"layers/1","path":"C:/missing.fs"})").status == 400);
  CHECK(f.call("GET", "/api/v1/output.jpg").status == 404);  // no renderer attached
  const json spec = json::parse(f.call("GET", "/api/v1/openapi.json").body);
  CHECK(spec["openapi"] == "3.1.0" && spec["paths"].contains("/layers/{n}/clips/{m}/trigger"));
}
