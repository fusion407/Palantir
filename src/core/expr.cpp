#include "core/expr.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>
#include <unordered_map>

namespace palantir::core {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Fn {
  const char* name;
  int argc;
};
constexpr Fn kFns[] = {{"sin", 1},  {"cos", 1},   {"tan", 1},   {"asin", 1},  {"acos", 1}, {"atan", 1},  {"atan2", 2},
                       {"abs", 1},  {"sign", 1},  {"floor", 1}, {"ceil", 1},  {"round", 1}, {"fract", 1}, {"sqrt", 1},
                       {"exp", 1},  {"log", 1},   {"min", 2},   {"max", 2},   {"pow", 2},  {"mod", 2},   {"clamp", 3},
                       {"mix", 3},  {"step", 2},  {"smoothstep", 3}};
constexpr const char* kVars[] = {"x", "t", "beat", "bpm", "bass", "lowmid", "mid", "high", "level"};
static_assert(std::size(kVars) == static_cast<size_t>(ExprVar::Count), "a name per variable");

double call(int fn, const double* a) {
  switch (fn) {
    case 0: return std::sin(a[0]);
    case 1: return std::cos(a[0]);
    case 2: return std::tan(a[0]);
    case 3: return std::asin(std::clamp(a[0], -1.0, 1.0));
    case 4: return std::acos(std::clamp(a[0], -1.0, 1.0));
    case 5: return std::atan(a[0]);
    case 6: return std::atan2(a[0], a[1]);
    case 7: return std::abs(a[0]);
    case 8: return a[0] > 0 ? 1.0 : a[0] < 0 ? -1.0 : 0.0;
    case 9: return std::floor(a[0]);
    case 10: return std::ceil(a[0]);
    case 11: return std::round(a[0]);
    case 12: return a[0] - std::floor(a[0]);
    case 13: return std::sqrt(std::max(a[0], 0.0));
    case 14: return std::exp(a[0]);
    case 15: return a[0] > 0 ? std::log(a[0]) : 0.0;
    case 16: return std::min(a[0], a[1]);
    case 17: return std::max(a[0], a[1]);
    case 18: return std::pow(a[0], a[1]);
    case 19: return a[1] != 0 ? a[0] - a[1] * std::floor(a[0] / a[1]) : 0.0;
    case 20: return std::clamp(a[0], std::min(a[1], a[2]), std::max(a[1], a[2]));
    case 21: return a[0] + (a[1] - a[0]) * a[2];
    case 22: return a[1] < a[0] ? 0.0 : 1.0;
    case 23: {
      const double d = a[1] - a[0];
      const double t = d != 0 ? std::clamp((a[2] - a[0]) / d, 0.0, 1.0) : (a[2] < a[0] ? 0.0 : 1.0);
      return t * t * (3 - 2 * t);
    }
  }
  return 0;
}

}  // namespace

// Recursive descent; emits stack code. Precedence, low to high:
// ?:  ||  &&  == !=  < > <= >=  + -  * / %  unary - !  ^ (right-assoc)  primary
class ExprParser {
 public:
  ExprParser(const std::string& s, std::vector<Expr::Op>& code) : s_(s), code_(code) {}
  bool parse(std::string& error) {
    ternary();
    skip();
    if (err_.empty() && i_ < s_.size()) fail("unexpected '" + std::string(1, s_[i_]) + "'");
    if (!err_.empty()) { error = err_ + " (at character " + std::to_string(errAt_ + 1) + ")"; return false; }
    return true;
  }

 private:
  void fail(const std::string& m) { if (err_.empty()) { err_ = m; errAt_ = i_; } }
  void skip() { while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_; }
  bool eat(const char* tok) {
    skip();
    const size_t n = std::char_traits<char>::length(tok);
    if (s_.compare(i_, n, tok) != 0) return false;
    i_ += n;
    return true;
  }
  void emit(Expr::Op::Kind k) { code_.push_back({k, 0, 0, 0, 0}); }

  void ternary() {
    logicOr();
    if (eat("?")) {
      ternary();
      if (!eat(":")) { fail("expected ':'"); return; }
      ternary();
      emit(Expr::Op::Select);
    }
  }
  void logicOr() { logicAnd(); while (eat("||")) { logicAnd(); emit(Expr::Op::Or); } }
  void logicAnd() { equality(); while (eat("&&")) { equality(); emit(Expr::Op::And); } }
  void equality() {
    compare();
    for (;;) {
      if (eat("==")) { compare(); emit(Expr::Op::Eq); }
      else if (eat("!=")) { compare(); emit(Expr::Op::Ne); }
      else return;
    }
  }
  void compare() {
    sum();
    for (;;) {
      if (eat("<=")) { sum(); emit(Expr::Op::Le); }
      else if (eat(">=")) { sum(); emit(Expr::Op::Ge); }
      else if (eat("<")) { sum(); emit(Expr::Op::Lt); }
      else if (eat(">")) { sum(); emit(Expr::Op::Gt); }
      else return;
    }
  }
  void sum() {
    product();
    for (;;) {
      if (eat("+")) { product(); emit(Expr::Op::Add); }
      else if (eat("-")) { product(); emit(Expr::Op::Sub); }
      else return;
    }
  }
  void product() {
    unary();
    for (;;) {
      if (eat("*")) { unary(); emit(Expr::Op::Mul); }
      else if (eat("/")) { unary(); emit(Expr::Op::Div); }
      else if (eat("%")) { unary(); emit(Expr::Op::Mod); }
      else return;
    }
  }
  void unary() {
    if (eat("-")) { unary(); emit(Expr::Op::Neg); return; }
    if (eat("+")) { unary(); return; }
    skip();
    if (i_ < s_.size() && s_[i_] == '!' && (i_ + 1 >= s_.size() || s_[i_ + 1] != '=')) { ++i_; unary(); emit(Expr::Op::Not); return; }
    power();
  }
  void power() {
    primary();
    if (eat("^")) { unary(); emit(Expr::Op::Pow); }  // right-associative, binds tighter than unary minus on the left
  }
  void primary() {
    skip();
    if (++depth_ > 64) { fail("too deeply nested"); return; }
    struct Guard { int& d; ~Guard() { --d; } } guard{depth_};
    if (i_ >= s_.size()) { fail("unexpected end"); return; }
    const char c = s_[i_];
    if (c == '(') {
      ++i_;
      ternary();
      if (!eat(")")) fail("expected ')'");
      return;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
      size_t used = 0;
      double v = 0;
      try { v = std::stod(s_.substr(i_), &used); } catch (...) { fail("bad number"); return; }
      i_ += used;
      code_.push_back({Expr::Op::Num, 0, 0, v, 0});
      return;
    }
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
      const size_t start = i_;
      while (i_ < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[i_])) || s_[i_] == '_')) ++i_;
      const std::string name = s_.substr(start, i_ - start);
      if (eat("(")) {
        int fn = -1;
        for (int k = 0; k < static_cast<int>(std::size(kFns)); ++k) if (name == kFns[k].name) fn = k;
        if (fn < 0) { i_ = start; fail("unknown function '" + name + "'"); return; }
        int argc = 0;
        if (!eat(")")) {
          do { ternary(); ++argc; } while (eat(","));
          if (!eat(")")) { fail("expected ')' or ','"); return; }
        }
        if (argc != kFns[fn].argc) { i_ = start; fail(name + "() takes " + std::to_string(kFns[fn].argc) + " argument(s)"); return; }
        code_.push_back({Expr::Op::Call, static_cast<unsigned char>(fn), static_cast<unsigned char>(argc), 0, 0});
        return;
      }
      if (name == "pi") { code_.push_back({Expr::Op::Num, 0, 0, kPi, 0}); return; }
      for (int k = 0; k < static_cast<int>(std::size(kVars)); ++k)
        if (name == kVars[k]) { code_.push_back({Expr::Op::Var, 0, 0, 0, k}); return; }
      i_ = start;
      fail("unknown name '" + name + "'");
      return;
    }
    fail("unexpected '" + std::string(1, c) + "'");
  }

  const std::string& s_;
  std::vector<Expr::Op>& code_;
  size_t i_ = 0, errAt_ = 0;
  int depth_ = 0;
  std::string err_;
};

std::shared_ptr<const Expr> Expr::compile(const std::string& src, std::string& error) {
  auto e = std::make_shared<Expr>();
  ExprParser p(src, e->code_);
  if (!p.parse(error)) return nullptr;
  if (e->code_.empty()) { error = "empty expression"; return nullptr; }
  return e;
}

std::shared_ptr<const Expr> Expr::cached(const std::string& src, std::string* error) {
  struct Entry { std::shared_ptr<const Expr> expr; std::string error; };
  static std::mutex m;
  static std::unordered_map<std::string, Entry> cache;
  std::lock_guard<std::mutex> lock(m);
  auto it = cache.find(src);
  if (it == cache.end()) {
    if (cache.size() > 1024) cache.clear();  // edits while typing leave many stale entries
    Entry e;
    e.expr = compile(src, e.error);
    it = cache.emplace(src, std::move(e)).first;
  }
  if (error) *error = it->second.error;
  return it->second.expr;
}

double Expr::eval(const ExprInputs& in) const {
  double stack[64];
  int sp = 0;
  for (const Op& op : code_) {
    if (sp >= 62) return 0;  // deeper than any sane expression
    switch (op.kind) {
      case Op::Num: stack[sp++] = op.num; break;
      case Op::Var: stack[sp++] = in.v[op.var]; break;
      case Op::Neg: stack[sp - 1] = -stack[sp - 1]; break;
      case Op::Not: stack[sp - 1] = stack[sp - 1] == 0 ? 1.0 : 0.0; break;
      case Op::Select: {
        const double b = stack[--sp], a = stack[--sp], c = stack[--sp];
        stack[sp++] = c != 0 ? a : b;
        break;
      }
      case Op::Call: {
        sp -= op.argc;
        stack[sp] = call(op.fn, &stack[sp]);
        ++sp;
        break;
      }
      default: {
        const double b = stack[--sp], a = stack[--sp];
        double r = 0;
        switch (op.kind) {
          case Op::Add: r = a + b; break;
          case Op::Sub: r = a - b; break;
          case Op::Mul: r = a * b; break;
          case Op::Div: r = b != 0 ? a / b : 0; break;
          case Op::Mod: r = b != 0 ? a - b * std::floor(a / b) : 0; break;
          case Op::Pow: r = std::pow(a, b); break;
          case Op::Lt: r = a < b; break;
          case Op::Gt: r = a > b; break;
          case Op::Le: r = a <= b; break;
          case Op::Ge: r = a >= b; break;
          case Op::Eq: r = a == b; break;
          case Op::Ne: r = a != b; break;
          case Op::And: r = (a != 0) && (b != 0); break;
          case Op::Or: r = (a != 0) || (b != 0); break;
          default: break;
        }
        stack[sp++] = r;
      }
    }
  }
  const double r = sp > 0 ? stack[sp - 1] : 0;
  return std::isfinite(r) ? r : 0;
}

const char* Expr::functionList() {
  return "sin cos tan asin acos atan atan2 abs sign floor ceil round fract sqrt exp log min max pow mod clamp mix step smoothstep";
}

}  // namespace palantir::core
