// Small math expressions for the Expression modifier, e.g.
//   x * (0.5 + 0.5 * sin(beat * pi))      smoothstep(0.2, 0.8, x)      bass > 0.6 ? 1 : x
// Numbers; + - * / % ^ (power); unary -; comparisons < > <= >= == != (1 or 0);
// && || ! ; a ? b : c; parentheses; variables and functions listed below.
// Compiled once to a small stack program, so evaluation every frame is cheap.
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace palantir::core {

// The variables an expression can read, in this order:
//   x      the value so far, 0..1 (the param's normalized value)
//   t      seconds (engine clock)       beat   BPM clock position (beats)     bpm
//   bass lowmid mid high level           audio band levels, 0..1
//   pi
enum class ExprVar { X, T, Beat, Bpm, Bass, LowMid, Mid, High, Level, Count };
struct ExprInputs {
  double v[static_cast<int>(ExprVar::Count)] = {};
  double& operator[](ExprVar k) { return v[static_cast<int>(k)]; }
};

class Expr {
 public:
  // Compiles `src`; nullptr with `error` (and the position) on a mistake.
  static std::shared_ptr<const Expr> compile(const std::string& src, std::string& error);
  // compile() with a cache by source text (thread-safe). Errors are cached too.
  static std::shared_ptr<const Expr> cached(const std::string& src, std::string* error = nullptr);
  double eval(const ExprInputs& in) const;

  // Function names, for help text: sin cos tan asin acos atan atan2 abs sign floor ceil
  // round fract sqrt exp log min max pow mod clamp mix step smoothstep.
  static const char* functionList();

  struct Op {
    enum Kind : unsigned char { Num, Var, Add, Sub, Mul, Div, Mod, Pow, Neg, Not, Lt, Gt, Le, Ge, Eq, Ne, And, Or, Select, Call } kind;
    unsigned char fn = 0, argc = 0;
    double num = 0;
    int var = 0;
  };

 private:
  std::vector<Op> code_;
  friend class ExprParser;
};

}  // namespace palantir::core
