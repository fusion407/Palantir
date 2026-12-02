// M22: relative (endless) encoders, API access token, WebSocket requests, OSCQuery.
#include <cmath>
#include <filesystem>

#include <nlohmann/json.hpp>

#include "api/http_server.h"
#include "api/rest_api.h"
#include "control/mapping.h"
#include "control/oscquery.h"
#include "control/router.h"
#include "core/engine.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
using control::ActionKind;
using control::CcMode;
using control::InputKind;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
bool near(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps; }
control::Event ccRaw(int n, int raw) { return {InputKind::MidiCC, 0, n, static_cast<float>(raw) / 127.f, {}, {}}; }
Engine gridEngine() {
  Engine e(makeDefaultComposition(2, 3));
  for (int l = 0; l < 2; ++l)
    for (int c = 0; c < 3; ++c) e.apply(cmd::AssignClip{l, c, {SourceKind::Generator, "g.fs"}, ""});
  return e;
}
void applyAll(Engine& e, const std::vector<Command>& cmds) { for (auto& c : cmds) e.apply(c); }
}  // namespace

TEST(relative_cc_encodings) {
  using control::relativeTicks;
  CHECK(relativeTicks(CcMode::RelativeTwos, 1) == 1 && relativeTicks(CcMode::RelativeTwos, 3) == 3);
  CHECK(relativeTicks(CcMode::RelativeTwos, 127) == -1 && relativeTicks(CcMode::RelativeTwos, 125) == -3);
  CHECK(relativeTicks(CcMode::RelativeOffset, 65) == 1 && relativeTicks(CcMode::RelativeOffset, 63) == -1 && relativeTicks(CcMode::RelativeOffset, 64) == 0);
  CHECK(relativeTicks(CcMode::RelativeSigned, 2) == 2 && relativeTicks(CcMode::RelativeSigned, 66) == -2);
  CHECK(relativeTicks(CcMode::Absolute, 100) == 0);
}

TEST(router_relative_encoder_steps_a_param) {
  Engine e = gridEngine();
  e.apply(cmd::SetParam{e.composition().layers[0].opacity.id, {0.5f, 0, 0, 0}});
  control::Router r;
  control::MappingSet set;
  set.bind({InputKind::MidiCC, -1, 20, {}}, {ActionKind::Param, -1, -1, "layers/1/opacity"});
  set.mappings[0].ccMode = CcMode::RelativeTwos;
  set.mappings[0].step = 0.01f;
  set.bind({InputKind::MidiCC, -1, 21, {}}, {ActionKind::NextColumn, -1, -1, {}});
  set.mappings[1].ccMode = CcMode::RelativeOffset;
  r.setMappings(set);
  std::vector<Command> out;
  // Three ticks right arrive in one frame, before any is applied: all three count.
  CHECK(r.handle(ccRaw(20, 1), e, out) && r.handle(ccRaw(20, 1), e, out) && r.handle(ccRaw(20, 1), e, out));
  applyAll(e, out);
  CHECK(near(e.composition().layers[0].opacity.value[0], 0.53));
  out.clear();
  r.handle(ccRaw(20, 126), e, out);  // two ticks left
  applyAll(e, out);
  CHECK(near(e.composition().layers[0].opacity.value[0], 0.51));
  // Changed elsewhere (the UI): the encoder continues from the new value.
  e.apply(cmd::SetParam{e.composition().layers[0].opacity.id, {0.2f, 0, 0, 0}});
  out.clear();
  r.handle(ccRaw(20, 5), e, out);
  applyAll(e, out);
  CHECK(near(e.composition().layers[0].opacity.value[0], 0.25));
  // Clamped at the ends.
  out.clear();
  r.handle(ccRaw(20, 63), e, out);
  r.handle(ccRaw(20, 63), e, out);
  applyAll(e, out);
  CHECK(near(e.composition().layers[0].opacity.value[0], 1.0));
  // An encoder on "next column": right = next, left = previous.
  out.clear();
  r.handle(ccRaw(21, 65), e, out);
  r.handle(ccRaw(21, 63), e, out);
  r.handle(ccRaw(21, 64), e, out);  // no movement: nothing
  CHECK(out.size() == 2 && std::holds_alternative<cmd::NextColumn>(out[0]) && std::holds_alternative<cmd::PrevColumn>(out[1]));
  // Learning a CC again keeps its mode.
  r.learnMode = true;
  r.armLearn({ActionKind::Param, -1, -1, "layers/2/opacity"});
  out.clear();
  r.handle(ccRaw(20, 1), e, out);
  const auto& learned = r.mappings().mappings.back();  // learned on channel 1, so a new binding
  CHECK(learned.in.channel == 0 && learned.ccMode == CcMode::RelativeTwos && near(learned.step, 0.01) && learned.action.param == "layers/2/opacity");
  // Saved and loaded.
  const fs::path file = fs::temp_directory_path() / "palantir_test_relative.json";
  std::string err;
  CHECK(control::saveMappings(r.mappings(), file, err));
  control::MappingSet loaded;
  CHECK(control::loadMappings(loaded, file, err));
  CHECK(loaded.mappings[0].ccMode == CcMode::RelativeTwos && near(loaded.mappings[0].step, 0.01) && loaded.mappings[1].ccMode == CcMode::RelativeOffset);
  fs::remove(file);
}

TEST(api_access_token) {
  api::HttpServer s;
  api::HttpRequest r;
  r.path = "/api/v1/composition";
  CHECK(s.authorized(r));  // no token set: open
  s.setAccessToken("s3cret");
  CHECK(!s.authorized(r));
  r.headers["authorization"] = "Bearer s3cret";
  CHECK(s.authorized(r));
  r.headers["authorization"] = "bearer s3cret";
  CHECK(s.authorized(r));
  r.headers["authorization"] = "Bearer s3cre";
  CHECK(!s.authorized(r));
  r.headers["authorization"] = "Bearer s3cretX";
  CHECK(!s.authorized(r));
  r.headers.clear();
  r.query = "width=640&token=s3cret";
  CHECK(s.authorized(r));
  r.query = "token=";
  CHECK(!s.authorized(r));
  r.path = "/index.html";  // the web remote page itself is served without it
  r.query.clear();
  CHECK(s.authorized(r));
}

TEST(websocket_requests) {
  Engine e = gridEngine();
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  json reply = json::parse(api::handleWebSocketRequest(R"({"id":7,"method":"PUT","path":"params/layers/1/opacity","body":{"value":0.25}})", ctx));
  CHECK(reply["type"] == "response" && reply["id"] == 7 && reply["status"] == 200);
  CHECK(near(e.composition().layers[0].opacity.value[0], 0.25));
  reply = json::parse(api::handleWebSocketRequest(R"({"id":"a","path":"/api/v1/composition"})", ctx));
  CHECK(reply["id"] == "a" && reply["status"] == 200 && reply["body"]["layers"].size() == 2);
  reply = json::parse(api::handleWebSocketRequest(R"({"id":8,"method":"POST","path":"layers/1/clips/2/trigger"})", ctx));
  CHECK(reply["status"] == 200 && e.composition().layers[0].activeColumn == 1);
  reply = json::parse(api::handleWebSocketRequest(R"({"id":9,"path":"layers/9"})", ctx));
  CHECK(reply["status"] == 404);
  reply = json::parse(api::handleWebSocketRequest("not json", ctx));
  CHECK(reply["status"] == 400 && !reply.contains("id"));
}

TEST(oscquery_tree) {
  Engine e = gridEngine();
  e.apply(cmd::SetParam{e.composition().layers[1].opacity.id, {0.75f, 0, 0, 0}});
  e.apply(cmd::TriggerClip{0, 2});
  auto q = control::oscQuery(e, "/", "", 7000);
  CHECK(q.status == 200);
  const json root = json::parse(q.body);
  const json& op = root["CONTENTS"]["palantir"]["CONTENTS"]["layers"]["CONTENTS"]["2"]["CONTENTS"]["opacity"];
  CHECK(op["FULL_PATH"] == "/palantir/layers/2/opacity" && op["TYPE"] == "f" && op["ACCESS"] == 3 && near(op["VALUE"][0].get<double>(), 0.75));
  CHECK(root["CONTENTS"]["palantir"]["CONTENTS"]["columns"]["CONTENTS"]["3"]["CONTENTS"]["connect"]["ACCESS"] == 2);
  q = control::oscQuery(e, "/palantir/layers/1/clips/3/connected", "VALUE", 7000);
  CHECK(q.status == 200 && json::parse(q.body)["VALUE"][0] == 1);
  q = control::oscQuery(e, "/palantir/tempo/", "", 7000);
  CHECK(q.status == 200 && json::parse(q.body)["CONTENTS"].contains("bpm"));
  CHECK(control::oscQuery(e, "/palantir/nope", "", 7000).status == 404);
  CHECK(control::oscQuery(e, "/palantir/clear", "VALUE", 7000).status == 204);
  CHECK(control::oscQuery(e, "/", "BOGUS", 7000).status == 400);
  q = control::oscQuery(e, "/", "HOST_INFO", 7000);
  const json info = json::parse(q.body);
  CHECK(info["OSC_PORT"] == 7000 && info["OSC_TRANSPORT"] == "UDP" && info["EXTENSIONS"]["VALUE"] == true);
}
