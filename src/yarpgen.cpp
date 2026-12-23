// YARPGen reimplementation: random generator of UB-free C programs for
// differential compiler testing. See AGENTS.md for the design.
//
// Output (in the -o directory):
//   init.h        declarations
//   func.c        test functions (the code under test)
//   driver.c      globals, main, checksum
//   expected.txt  checksum predicted by the generator
//   meta.json     shuffled parameters and counts, for diversity metrics
#include "ir.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// ---------------------------------------------------------------- random
// Own generator and distributions: a seed gives the same test everywhere.
struct Rng {
  uint64_t s[4];
  static uint64_t splitmix(uint64_t &x) {
    uint64_t z = (x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }
  explicit Rng(uint64_t seed) {
    for (auto &v : s) v = splitmix(seed);
  }
  static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
  uint64_t next() {  // xoshiro256**
    uint64_t r = rotl(s[1] * 5, 7) * 9, t = s[1] << 17;
    s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl(s[3], 45);
    return r;
  }
  uint64_t below(uint64_t n) { return n ? next() % n : 0; }
  int range(int lo, int hi) { return lo + (int)below((uint64_t)(hi - lo + 1)); }
  double unit() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
  bool chance(double p) { return unit() < p; }
  int weighted(const double *w, int n) {
    double tot = 0;
    for (int i = 0; i < n; ++i) tot += w[i];
    CHECK(tot > 0);
    double x = unit() * tot;
    for (int i = 0; i < n; ++i) {
      if (x < w[i]) return i;
      x -= w[i];
    }
    for (int i = n - 1; i >= 0; --i)
      if (w[i] > 0) return i;
    return 0;
  }
};

// ---------------------------------------------------------------- types
enum TypeId {
  T_SCHAR, T_UCHAR, T_SHORT, T_USHORT, T_INT, T_UINT, T_LONG, T_ULONG, T_LLONG, T_ULLONG,
  T_BOOL,  // C++ only
  T_COUNT
};
struct TypeInfo {
  const char *name;
  int bits;
  bool sgn;
  int rank;
  const char *suffix;
};
// LP64. Plain `char` is never used: it is unsigned on AArch64 Linux.
static const TypeInfo TI[T_COUNT] = {
    {"signed char", 8, true, 1, ""},   {"unsigned char", 8, false, 1, ""},
    {"short", 16, true, 2, ""},        {"unsigned short", 16, false, 2, ""},
    {"int", 32, true, 3, ""},          {"unsigned int", 32, false, 3, "U"},
    {"long", 64, true, 4, "L"},        {"unsigned long", 64, false, 4, "UL"},
    {"long long", 64, true, 5, "LL"},  {"unsigned long long", 64, false, 5, "ULL"},
    {"bool", 1, false, 0, ""},
};
static Desc desc(TypeId t) { return Desc{TI[t].bits, TI[t].sgn}; }
static TypeId promote(TypeId t) { return TI[t].rank < 3 ? T_INT : t; }
// Usual arithmetic conversions.
static TypeId common(TypeId a, TypeId b) {
  a = promote(a);
  b = promote(b);
  if (a == b) return a;
  if (TI[a].sgn == TI[b].sgn) return TI[a].rank >= TI[b].rank ? a : b;
  TypeId u = TI[a].sgn ? b : a, s = TI[a].sgn ? a : b;
  if (TI[u].rank >= TI[s].rank) return u;
  if (TI[s].bits > TI[u].bits) return s;
  return (TypeId)(s + 1);  // unsigned counterpart of the signed type
}

static const char *OP_STR[OP_COUNT] = {"+", "-", "~", "!", "+", "-", "*", "/", "%", "&", "|",
                                       "^", "<<", ">>", "<", ">", "<=", ">=", "==", "!=", "&&", "||"};
static const char *OP_NAME[OP_COUNT] = {"plus", "neg", "bitnot", "lognot", "add", "sub", "mul",
                                        "div", "mod", "and", "or", "xor", "shl", "shr", "lt",
                                        "gt", "le", "ge", "eq", "ne", "land", "lor"};

// ---------------------------------------------------------------- IR
struct Var {
  enum Cat { INPUT, MIXED, OUTPUT, LOCAL };
  std::string name;  // how the object is spelled in expressions: x, a[2], s.m1
  TypeId type;
  Cat cat;
  bool is_const;
  i128 init;
  int agg = -1;      // owning array or struct, -1 for a standalone variable
  int bf = 0;        // bit-field width, 0 if not a bit-field
  bool is_static = false;  // C++ only: static data member
};
// The range of values the object can hold.
static Desc vdesc(const Var &v) { return v.bf ? Desc{v.bf, TI[v.type].sgn} : desc(v.type); }
// Conversion of a value to a type. Conversion to bool is a test against zero.
static i128 conv(TypeId t, i128 v) { return t == T_BOOL ? (i128)(v != 0) : wrap(desc(t), v); }
static i128 vconv(const Var &var, i128 v) { return var.bf ? wrap(vdesc(var), v) : conv(var.type, v); }

// A global array or struct. Each element or member is a Var of its own, so
// value tracking does not care about aggregates at all.
struct Agg {
  bool is_struct;
  std::string name;
  TypeId elem;
  Var::Cat cat;
  bool is_const;
  std::vector<int> members;
  int akind = 0;  // arrays in C++: 0 C array, 1 std::array, 2 std::vector, 3 std::valarray
};
// A global pointer that always points at one global object. The compiler
// under test cannot see where it points.
struct Ptr {
  std::string name;
  int target;
};

struct Expr;
typedef std::unique_ptr<Expr> EP;
struct Expr {
  enum Kind { CONST, VAR, UNARY, BINARY, TERNARY, CAST } kind = CONST;
  Op op = U_PLUS;
  TypeId type = T_INT;  // result type; for CAST also the target type
  i128 val = 0;         // concrete value at this point of execution
  int var = -1;
  int ptr = -1;         // VAR only: access through this pointer instead of by name
  std::vector<EP> k;
};

struct Stmt {
  enum Kind { DECL, ASSIGN, IF } kind = DECL;
  int var = -1;
  int ptr = -1;  // ASSIGN only: store through this pointer
  EP e;
  std::vector<Stmt> a, b;
  bool has_else = false;
};

static EP mk(Expr::Kind kind) {
  EP e(new Expr);
  e->kind = kind;
  return e;
}
static EP mk_const(TypeId t, i128 v) {
  EP e = mk(Expr::CONST);
  e->type = t;
  e->val = v;
  return e;
}
static EP clone(const Expr &e) {
  EP c(new Expr);
  c->kind = e.kind; c->op = e.op; c->type = e.type; c->val = e.val; c->var = e.var;
  c->ptr = e.ptr;
  for (auto &kid : e.k) c->k.push_back(clone(*kid));
  return c;
}
static int tree_size(const Expr &e) {
  int n = 1;
  for (auto &kid : e.k) n += tree_size(*kid);
  return n;
}

// ---------------------------------------------------------------- policies
enum { C_NONE = -1, C_ADD, C_BIT, C_LOG, C_MUL, C_BITSHIFT, C_ADDMUL, C_COUNT };
static const char *CTX_NAME[C_COUNT] = {"additive", "bitwise", "logical", "multiplicative",
                                        "bitwise_shift", "additive_multiplicative"};
static const std::vector<Op> CTX_BIN[C_COUNT] = {
    {B_ADD, B_SUB}, {B_AND, B_OR, B_XOR}, {B_LAND, B_LOR}, {B_MUL, B_DIV},
    {B_AND, B_OR, B_XOR, B_SHL, B_SHR}, {B_ADD, B_SUB, B_MUL, B_DIV}};
static const std::vector<Op> CTX_UN[C_COUNT] = {{U_NEG}, {U_BITNOT}, {U_LOGNOT}, {},
                                                {U_BITNOT}, {U_NEG}};

// Every random choice is governed by a weight here. With policies on, the
// weights themselves are randomized per test ("parameter shuffling").
struct Params {
  bool policies = true;
  double stmt_w[3] = {3, 5, 1.5};                 // declaration, assignment, if
  double else_p = 0.5;
  double node_w[6] = {2, 1.5, 6, 0.8, 1.2, 0.8};  // leaf, unary, binary, ternary, cast, reused subexpression
  double unary_w[4] = {0.3, 1, 1, 0.6};           // + - ~ !
  double binary_w[18] = {3, 3, 2, 1.5, 1.5, 2, 2, 2, 1.5, 1.5, 1, 1, 1, 1, 1, 1, 1, 1};
  double leaf_w[2] = {1, 2.5};                    // constant, variable
  double read_w[3] = {3, 1.5, 2};                 // input, mixed, local
  double dest_w[3] = {2, 2, 2};                   // local, mixed, output
  double vtype_w[T_COUNT] = {1, 1, 1, 1, 2, 2, 1, 1, 1, 1};
  double cast_w[T_COUNT] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  double ctype_w[6] = {3, 2, 1, 1, 1, 1};         // int .. unsigned long long
  double ckind_w[5] = {2, 2, 2, 2, 2};            // reused, small, near a limit, bit block, random
  double cmod_w[3] = {2, 1, 1};                   // reused as is, negated, complemented
  double ctx_p = 0.12;                            // start an operator context at a subtree
  double ctx_w[C_COUNT] = {1, 1, 1, 1, 1, 1};
  double constctx_p = 0.06;                       // start a constant context at a subtree
  double constctx_w[2] = {1, 1};                  // all leaves constant, half of them
  double region_p = 0.2;                          // start a context over a run of statements
  int region_len = 4;
  double cse_add_p = 0.15;
  int max_depth = 5;
  double const_input_p = 0.3;
  int block_stmts = 12;
  double ptr_p = 0.3;       // access through a pointer when one exists
  double bitfield_p = 0.3;  // a struct member is a bit-field
  // C++ only
  double akind_w[4] = {2, 1, 1, 1};  // C array, std::array, std::vector, std::valarray
  double at_p = 0.3;                 // element access through .at(i) instead of [i]
  double static_p = 0.2;             // a struct member is static

  void without_policies() {
    policies = false;
    node_w[5] = 0;
    cse_add_p = 0;
    ctx_p = constctx_p = region_p = 0;
    double only_random[5] = {0, 0, 0, 0, 1};
    memcpy(ckind_w, only_random, sizeof ckind_w);
  }
  void shuffle(Rng &r) {
    static const double F[7] = {0.125, 0.25, 0.5, 1, 2, 4, 8};
    auto sk = [&](double *w, int n) {
      for (int i = 0; i < n; ++i) w[i] *= F[r.below(7)];
    };
    sk(stmt_w, 3); sk(node_w, 6); sk(unary_w, 4); sk(binary_w, 18); sk(leaf_w, 2);
    sk(read_w, 3); sk(dest_w, 3); sk(vtype_w, T_COUNT); sk(cast_w, T_COUNT); sk(ctype_w, 6);
    sk(ckind_w, 5); sk(cmod_w, 3); sk(ctx_w, C_COUNT); sk(constctx_w, 2);
    static const double P[6] = {0.02, 0.05, 0.1, 0.2, 0.35, 0.5};
    else_p = P[r.below(6)] + 0.2;
    ctx_p = P[r.below(6)];
    constctx_p = P[r.below(5)] * 0.5;
    region_p = P[r.below(6)];
    region_len = r.range(1, 8);
    cse_add_p = P[r.below(6)];
    max_depth = r.range(3, 6);
    const_input_p = P[r.below(6)];
    block_stmts = r.range(6, 20);
    ptr_p = P[r.below(6)];
    bitfield_p = P[r.below(6)];
    sk(akind_w, 4);
    at_p = P[r.below(6)];
    static_p = P[r.below(6)];
  }
};

struct Stats {
  long rewrites[OP_COUNT] = {};
  long ctx_started[C_COUNT] = {};
  long const_ctx = 0, cse_added = 0, cse_reused = 0, const_reused = 0, consts = 0, via_ptr = 0;
};

// ---------------------------------------------------------------- generator
struct Gen {
  Rng rng;
  Params P;
  Stats st;
  std::vector<Var> vars;
  std::vector<i128> state;  // current value of every variable
  std::vector<Agg> aggs;
  std::vector<Ptr> ptrs;
  std::vector<std::vector<int>> ptrs_of;  // pointers aimed at each variable
  std::vector<int> inputs, mixed, outputs, scope;
  struct Cse {
    EP e;
    int max_local;
    int size;
  };
  // Nodes still allowed in the current statement's expression. Reused
  // subexpressions can contain each other, so without a cap expressions grow
  // exponentially (one early test reached 238 MB of source).
  int node_budget = 0;
  static constexpr int MAX_EXPR_NODES = 300, MAX_CSE_NODES = 48;
  std::vector<Cse> cse;
  struct KConst {
    TypeId t;
    i128 v;
  };
  std::vector<KConst> cbuf;
  std::vector<std::vector<Stmt>> funcs;
  int budget = 0;
  int max_if_depth = 3;
  bool cxx = false;  // emit C++ instead of C

  struct Cx {
    int op = C_NONE;  // operator context
    int cmode = 0;    // 0 none, 1 all leaves constant, 2 half of them
  };

  explicit Gen(uint64_t seed) : rng(seed) {}

  int add_var(Var v) {
    int id = (int)vars.size();
    state.push_back(v.init);
    vars.push_back(std::move(v));
    ptrs_of.emplace_back();
    return id;
  }
  int new_var(Var::Cat cat, TypeId t, const char *prefix, i128 init, bool is_const) {
    return add_var(Var{std::string(prefix) + std::to_string(vars.size()), t, cat, is_const, init});
  }
  // Maybe reach a variable through one of the pointers aimed at it.
  int pick_ptr(int var) {
    if (ptrs_of[var].empty() || !rng.chance(P.ptr_p)) return -1;
    ++st.via_ptr;
    return ptrs_of[var][rng.below(ptrs_of[var].size())];
  }

  // -------- analysis: type, value, and UB removal for one node whose
  // children are already analyzed (the paper's bottom-up invariant).
  void finish(Expr *e) {
    switch (e->kind) {
      case Expr::CONST: break;
      case Expr::VAR:
        // A bit-field narrower than int promotes to int whatever its sign.
        e->type = vars[e->var].bf ? T_INT : vars[e->var].type;
        e->val = state[e->var];
        break;
      case Expr::CAST: e->val = conv(e->type, e->k[0]->val); break;
      case Expr::UNARY: {
        Expr *x = e->k[0].get();
        if (e->op == U_LOGNOT) {
          e->type = T_INT;
          e->val = x->val == 0;
          break;
        }
        TypeId pt = promote(x->type);
        i128 out;
        if (!eval_unary(e->op, desc(pt), x->val, out)) {
          ++st.rewrites[e->op];
          e->op = rewrite_unary(e->op);
          CHECK(eval_unary(e->op, desc(pt), x->val, out));
        }
        e->type = pt;
        e->val = out;
        break;
      }
      case Expr::BINARY: {
        Expr *l = e->k[0].get(), *r = e->k[1].get();
        if (e->op == B_LAND || e->op == B_LOR) {
          e->type = T_INT;
          e->val = e->op == B_LAND ? (l->val != 0 && r->val != 0) : (l->val != 0 || r->val != 0);
          break;
        }
        if (e->op == B_SHL || e->op == B_SHR) {
          finish_shift(e);
          break;
        }
        TypeId ct = common(l->type, r->type);
        Desc d = desc(ct);
        i128 a = wrap(d, l->val), b = wrap(d, r->val);
        if (e->op >= B_LT && e->op <= B_NE) {
          bool v = e->op == B_LT ? a < b : e->op == B_GT ? a > b : e->op == B_LE ? a <= b
                 : e->op == B_GE ? a >= b : e->op == B_EQ ? a == b : a != b;
          e->type = T_INT;
          e->val = v;
          break;
        }
        i128 out;
        if (!eval_arith(e->op, d, a, b, out)) {
          ++st.rewrites[e->op];
          e->op = rewrite_arith(e->op, d, a, b);
          CHECK(eval_arith(e->op, d, a, b, out));
        }
        e->type = ct;
        e->val = out;
        break;
      }
      case Expr::TERNARY: {
        TypeId ct = common(e->k[1]->type, e->k[2]->type);
        e->type = ct;
        e->val = wrap(desc(ct), e->k[0]->val != 0 ? e->k[1]->val : e->k[2]->val);
        break;
      }
    }
  }

  void finish_shift(Expr *e) {
    TypeId ta = promote(e->k[0]->type), tb = promote(e->k[1]->type);
    Desc da = desc(ta), db = desc(tb);
    i128 a = e->k[0]->val, b = e->k[1]->val;  // promotion preserves values
    ShiftPlan p = plan_shift(e->op, da, a, db, b, [&](int n) { return rng.range(0, n); });
    if (p.kind == ShiftPlan::USE_LEFT || p.kind == ShiftPlan::USE_RIGHT) {
      ++st.rewrites[e->op];
      EP c = std::move(e->k[p.kind == ShiftPlan::USE_LEFT ? 0 : 1]);
      Expr tmp = std::move(*c);
      *e = std::move(tmp);  // the child is already analyzed
      return;
    }
    if (p.kind == ShiftPlan::FIX) {
      ++st.rewrites[e->op];
      if (p.fix_left) {
        EP n = mk(Expr::BINARY);
        n->op = B_ADD;
        n->k.push_back(std::move(e->k[0]));
        n->k.push_back(mk_const(ta, tmax(da)));
        finish(n.get());
        e->k[0] = std::move(n);
      }
      if (p.fix_count) {
        if (p.count_as_const) {
          e->k[1] = mk_const(T_INT, p.target);
        } else {
          EP n = mk(Expr::BINARY);
          n->op = p.count_add ? B_ADD : B_SUB;
          n->k.push_back(std::move(e->k[1]));
          n->k.push_back(mk_const(tb, p.c));
          finish(n.get());
          e->k[1] = std::move(n);
        }
        CHECK(e->k[1]->val == p.target);
      }
      CHECK(promote(e->k[0]->type) == ta);
      a = e->k[0]->val;
      b = e->k[1]->val;
    }
    i128 out;
    CHECK(eval_shift(e->op, da, a, b, out));
    e->type = ta;
    e->val = out;
  }

  // Re-analyze a whole tree in the current state (used for reused subexpressions).
  void refinish(Expr *e) {
    for (auto &kid : e->k) refinish(kid.get());
    finish(e);
  }

  // -------- expressions
  Op pick_op(const std::vector<Op> *allowed, const double *weights, Op first, int n) {
    double w[18];
    for (int i = 0; i < n; ++i) {
      Op op = (Op)(first + i);
      bool ok = !allowed || std::find(allowed->begin(), allowed->end(), op) != allowed->end();
      w[i] = ok ? weights[i] : 0;
    }
    return (Op)(first + rng.weighted(w, n));
  }

  EP gen_const(Cx cx) {
    TypeId t = (TypeId)(T_INT + rng.weighted(P.ctype_w, 6));
    Desc d = desc(t);
    i128 v = 0;
    double w[5];
    memcpy(w, P.ckind_w, sizeof w);
    if (cbuf.empty() || cx.op == C_LOG) w[0] = 0;
    if (w[0] + w[1] + w[2] + w[3] + w[4] <= 0) w[4] = 1;
    switch (rng.weighted(w, 5)) {
      case 0: {  // reuse an earlier constant, possibly negated or complemented
        KConst c = cbuf[rng.below(cbuf.size())];
        t = c.t;
        d = desc(t);
        int m = rng.weighted(P.cmod_w, 3);
        v = m == 0 ? c.v : m == 1 ? wrap(d, -c.v) : wrap(d, ~c.v);
        ++st.const_reused;
        break;
      }
      case 1: v = d.sgn ? rng.range(-16, 16) : rng.range(0, 16); break;
      case 2: {  // near the limit of some type
        Desc sd = desc((TypeId)rng.below(T_COUNT));
        int k = rng.range(0, 8);
        v = wrap(d, rng.chance(0.5) ? tmax(sd) - k : tmin(sd) + k);
        break;
      }
      case 3: {  // contiguous block of ones
        int len = rng.range(1, d.bits), pos = rng.range(0, d.bits - len);
        u128 u = (((u128)1 << len) - 1) << pos;
        v = wrap(d, (i128)u);
        if (rng.chance(0.3)) v = wrap(d, ~v);
        break;
      }
      default: v = wrap(d, (i128)rng.next()); break;
    }
    if (P.policies) {
      if (cbuf.size() < 32) cbuf.push_back(KConst{t, v});
      else cbuf[rng.below(cbuf.size())] = KConst{t, v};
    }
    ++st.consts;
    return mk_const(t, v);
  }

  EP gen_leaf(Cx cx) {
    bool want_const = cx.cmode == 1 ? true
                    : cx.cmode == 2 ? rng.chance(0.5) : rng.weighted(P.leaf_w, 2) == 0;
    if (!want_const) {
      const std::vector<int> *cand[3] = {&inputs, &mixed, &scope};
      double w[3];
      double tot = 0;
      for (int i = 0; i < 3; ++i) tot += (w[i] = cand[i]->empty() ? 0 : P.read_w[i]);
      if (tot > 0) {
        const std::vector<int> &c = *cand[rng.weighted(w, 3)];
        EP e = mk(Expr::VAR);
        e->var = c[rng.below(c.size())];
        e->ptr = pick_ptr(e->var);
        finish(e.get());
        return e;
      }
    }
    return gen_const(cx);
  }

  int max_local(const Expr &e) {
    int m = (e.kind == Expr::VAR && vars[e.var].cat == Var::LOCAL) ? e.var : -1;
    for (auto &kid : e.k) m = std::max(m, max_local(*kid));
    return m;
  }

  EP gen_expr(int depth, Cx cx) {
    if (P.policies) {
      if (cx.op == C_NONE && rng.chance(P.ctx_p)) {
        cx.op = rng.weighted(P.ctx_w, C_COUNT);
        ++st.ctx_started[cx.op];
      }
      if (cx.cmode == 0 && rng.chance(P.constctx_p)) {
        cx.cmode = 1 + rng.weighted(P.constctx_w, 2);
        ++st.const_ctx;
      }
    }
    --node_budget;
    int kind = 0;
    if (depth < P.max_depth && node_budget > 0) {
      double w[6];
      memcpy(w, P.node_w, sizeof w);
      if (depth == 0) w[0] = 0;  // a statement's expression is never a bare leaf
      if (cx.op != C_NONE) {
        w[3] = w[4] = 0;
        if (CTX_UN[cx.op].empty()) w[1] = 0;
      }
      if (cse.empty() || cx.cmode == 1) w[5] = 0;
      if (w[0] + w[1] + w[2] + w[3] + w[4] + w[5] <= 0) w[2] = 1;
      kind = rng.weighted(w, 6);
    }
    EP e;
    switch (kind) {
      case 0: return gen_leaf(cx);
      case 1:
        e = mk(Expr::UNARY);
        e->op = pick_op(cx.op == C_NONE ? nullptr : &CTX_UN[cx.op], P.unary_w, U_PLUS, 4);
        e->k.push_back(gen_expr(depth + 1, cx));
        break;
      case 2:
        e = mk(Expr::BINARY);
        e->op = pick_op(cx.op == C_NONE ? nullptr : &CTX_BIN[cx.op], P.binary_w, B_ADD, 18);
        e->k.push_back(gen_expr(depth + 1, cx));
        e->k.push_back(gen_expr(depth + 1, cx));
        break;
      case 3:
        e = mk(Expr::TERNARY);
        for (int i = 0; i < 3; ++i) e->k.push_back(gen_expr(depth + 1, cx));
        break;
      case 4:
        e = mk(Expr::CAST);
        e->type = (TypeId)rng.weighted(P.cast_w, T_COUNT);
        e->k.push_back(gen_expr(depth + 1, cx));
        break;
      default: {
        const Cse &c = cse[rng.below(cse.size())];
        if (c.size > node_budget) return gen_leaf(cx);
        node_budget -= c.size;
        e = clone(*c.e);
        refinish(e.get());
        ++st.cse_reused;
        return e;
      }
    }
    finish(e.get());
    int size = tree_size(*e);
    if (P.cse_add_p > 0 && size >= 3 && size <= MAX_CSE_NODES && rng.chance(P.cse_add_p)) {
      Cse c{clone(*e), max_local(*e), size};
      if (cse.size() < 16) cse.push_back(std::move(c));
      else cse[rng.below(cse.size())] = std::move(c);
      ++st.cse_added;
    }
    return e;
  }

  // -------- statements
  void gen_block(std::vector<Stmt> &out, int depth, int n) {
    size_t scope_mark = scope.size();
    int var_mark = (int)vars.size();
    Cx region;
    int region_left = 0;
    for (int i = 0; i < n && budget > 0; ++i) {
      --budget;
      if (P.policies && region_left == 0 && rng.chance(P.region_p)) {
        region = Cx{};
        region.op = rng.weighted(P.ctx_w, C_COUNT);
        ++st.ctx_started[region.op];
        region_left = rng.range(1, P.region_len);
      }
      Cx cx = region_left > 0 ? region : Cx{};
      if (region_left > 0) --region_left;

      double w[3];
      memcpy(w, P.stmt_w, sizeof w);
      if (depth >= max_if_depth) w[2] = 0;
      if (w[0] + w[1] + w[2] <= 0) w[1] = 1;
      Stmt s;
      s.kind = (Stmt::Kind)rng.weighted(w, 3);
      node_budget = MAX_EXPR_NODES;
      s.e = gen_expr(0, cx);
      if (s.kind == Stmt::DECL) {
        TypeId t = (TypeId)rng.weighted(P.vtype_w, T_COUNT);
        s.var = new_var(Var::LOCAL, t, "l_", conv(t, s.e->val), false);
        scope.push_back(s.var);  // after the initializer: it must not use itself
      } else if (s.kind == Stmt::ASSIGN) {
        const std::vector<int> *cand[3] = {&scope, &mixed, &outputs};
        double dw[3];
        for (int j = 0; j < 3; ++j) dw[j] = cand[j]->empty() ? 0 : P.dest_w[j];
        const std::vector<int> &c = *cand[rng.weighted(dw, 3)];
        s.var = c[rng.below(c.size())];
        s.ptr = pick_ptr(s.var);
        state[s.var] = vconv(vars[s.var], s.e->val);
      } else {
        bool taken = s.e->val != 0;
        s.has_else = rng.chance(P.else_p);
        gen_branch(s.a, depth + 1, taken);
        if (s.has_else) gen_branch(s.b, depth + 1, !taken);
      }
      out.push_back(std::move(s));
    }
    scope.resize(scope_mark);
    // Reused subexpressions must not mention locals that just left scope.
    cse.erase(std::remove_if(cse.begin(), cse.end(),
                             [&](const Cse &c) { return c.max_local >= var_mark; }),
              cse.end());
  }

  // A branch that will not execute is generated on a scratch copy of the
  // state, so its code is plausible but its effects are discarded.
  void gen_branch(std::vector<Stmt> &out, int depth, bool live) {
    int n = rng.range(1, std::max(2, P.block_stmts / 2));
    if (live) {
      gen_block(out, depth, n);
      return;
    }
    std::vector<i128> saved = state;
    gen_block(out, depth, n);
    saved.resize(state.size());
    state = std::move(saved);
  }

  void generate(int stmts) {
    if (cxx) P.vtype_w[T_BOOL] = P.cast_w[T_BOOL] = 1;
    if (P.policies) P.shuffle(rng);
    budget = stmts > 0 ? stmts : rng.range(60, 300);
    // Many destinations keep stores live: a store that is overwritten before
    // the checksum is dead code to the compiler.
    int ni = rng.range(6, 20), nm = rng.range(4, 16), no = rng.range(8, 30);
    auto init_value = [&](TypeId t) {
      EP c = gen_const(Cx{});
      return conv(t, c->val);
    };
    for (int i = 0; i < ni; ++i) {
      TypeId t = (TypeId)rng.weighted(P.vtype_w, T_COUNT);
      inputs.push_back(new_var(Var::INPUT, t, "in_", init_value(t), rng.chance(P.const_input_p)));
    }
    for (int i = 0; i < nm; ++i) {
      TypeId t = (TypeId)rng.weighted(P.vtype_w, T_COUNT);
      mixed.push_back(new_var(Var::MIXED, t, "mx_", init_value(t), false));
    }
    for (int i = 0; i < no; ++i) {
      TypeId t = (TypeId)rng.weighted(P.vtype_w, T_COUNT);
      outputs.push_back(new_var(Var::OUTPUT, t, "out_", init_value(t), false));
    }
    // Arrays and structs: every element or member becomes a variable.
    int na = rng.range(0, 4), ns = rng.range(0, 3);
    for (int i = 0; i < na + ns; ++i) {
      Agg a;
      a.is_struct = i >= na;
      a.name = std::string(a.is_struct ? "s_" : "a_") + std::to_string(aggs.size());
      a.cat = (Var::Cat)rng.below(3);
      a.is_const = a.cat == Var::INPUT && rng.chance(P.const_input_p);
      a.elem = (TypeId)rng.weighted(P.vtype_w, T_COUNT);
      if (cxx && !a.is_struct) {
        a.akind = rng.weighted(P.akind_w, 4);
        // std::vector<bool> is a packed special case without real elements.
        if (a.elem == T_BOOL && a.akind == 2) a.akind = 1;
      }
      std::vector<int> &list = a.cat == Var::INPUT ? inputs : a.cat == Var::MIXED ? mixed : outputs;
      int n = rng.range(2, 8);
      for (int j = 0; j < n; ++j) {
        Var v;
        v.cat = a.cat;
        v.is_const = a.is_const;
        v.agg = (int)aggs.size();
        v.type = a.elem;
        if (a.is_struct) {
          v.type = (TypeId)rng.weighted(P.vtype_w, T_COUNT);
          // C bit-fields: int or unsigned with explicit sign, narrower than int.
          if (rng.chance(P.bitfield_p)) {
            v.type = rng.chance(0.5) ? T_INT : T_UINT;
            v.bf = rng.range(1, 31);
          }
          v.is_static = cxx && !v.bf && rng.chance(P.static_p);
          v.name = a.name + ".m" + std::to_string(j);
        } else {
          bool at = (a.akind == 1 || a.akind == 2) && rng.chance(P.at_p);
          v.name = a.name + (at ? ".at(" : "[") + std::to_string(j) + (at ? ")" : "]");
        }
        v.init = vconv(v, gen_const(Cx{})->val);
        int id = add_var(v);
        a.members.push_back(id);
        list.push_back(id);
      }
      aggs.push_back(a);
    }
    int np = rng.range(0, 6);
    for (int i = 0; i < np; ++i) {
      int target = (int)rng.below(vars.size());
      if (vars[target].bf) continue;  // a bit-field has no address
      ptrs_of[target].push_back((int)ptrs.size());
      ptrs.push_back(Ptr{"p_" + std::to_string(ptrs.size()), target});
    }
    cbuf.clear();  // initial values stay hidden from the test functions
    int nf = rng.range(1, 3);
    for (int f = 0; f < nf && budget > 0; ++f) {
      funcs.emplace_back();
      gen_block(funcs.back(), 0, std::max(1, budget / (nf - f)));
    }
  }

  uint64_t checksum() const {
    uint64_t h = 0;
    auto mix = [&](int id) {
      uint64_t v = (uint64_t)state[id];
      h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    };
    for (int id : mixed) mix(id);
    for (int id : outputs) mix(id);
    return h;
  }
};

// ---------------------------------------------------------------- emission
static std::string u_to_s(u128 v) {
  if (v == 0) return "0";
  std::string s;
  while (v > 0) {
    s.insert(s.begin(), (char)('0' + (int)(v % 10)));
    v /= 10;
  }
  return s;
}
// A constant expression of exactly type t (t is int or wider).
static std::string lit(TypeId t, i128 v) {
  std::string suf = TI[t].suffix;
  if (v >= 0) return u_to_s((u128)v) + suf;
  Desc d = desc(t);
  if (v == tmin(d)) return "(-" + u_to_s((u128)tmax(d)) + suf + " - 1" + suf + ")";
  return "(-" + u_to_s((u128)(-v)) + suf + ")";
}
// An initializer for a variable of any type; the value is in the type's range.
static std::string init_lit(TypeId t, i128 v) {
  if (t == T_BOOL) return v ? "true" : "false";
  return lit(TI[t].bits == 64 ? t : T_LLONG, v);
}
// Declarator of an array in its chosen representation.
static std::string array_decl(const Agg &a) {
  std::string t = TI[a.elem].name, n = std::to_string(a.members.size());
  switch (a.akind) {
    case 1: return "std::array<" + t + ", " + n + "> " + a.name;
    case 2: return "std::vector<" + t + "> " + a.name;
    case 3: return "std::valarray<" + t + "> " + a.name;
    default: return t + " " + a.name + "[" + n + "]";
  }
}

static std::string ref(const Gen &g, int var, int ptr) {
  return ptr >= 0 ? "(*" + g.ptrs[ptr].name + ")" : g.vars[var].name;
}

static std::string emit(const Gen &g, const Expr &e);

// One arm of a conditional. In C++ a conditional whose arms are lvalues of
// the same type is itself an lvalue, and a bit-field if an arm is one; how
// such a result promotes is not something to rely on across compilers. A
// unary plus turns a bit-field arm into the promoted int the evaluator
// assumes. C promotes both arms anyway.
static std::string arm(const Gen &g, const Expr &e) {
  std::string s = emit(g, e);
  if (g.cxx && e.kind == Expr::VAR && g.vars[e.var].bf) return "(+" + s + ")";
  return s;
}

static std::string emit(const Gen &g, const Expr &e) {
  switch (e.kind) {
    case Expr::CONST: return lit(e.type, e.val);
    case Expr::VAR: return ref(g, e.var, e.ptr);
    case Expr::CAST: return std::string("((") + TI[e.type].name + ")" + emit(g, *e.k[0]) + ")";
    case Expr::UNARY: return std::string("(") + OP_STR[e.op] + emit(g, *e.k[0]) + ")";
    case Expr::BINARY:
      return "(" + emit(g, *e.k[0]) + " " + OP_STR[e.op] + " " + emit(g, *e.k[1]) + ")";
    case Expr::TERNARY:
      return "(" + emit(g, *e.k[0]) + " ? " + arm(g, *e.k[1]) + " : " + arm(g, *e.k[2]) + ")";
  }
  return "";
}

static void emit_block(const Gen &g, const std::vector<Stmt> &b, int ind, FILE *f) {
  std::string pad(ind * 2, ' ');
  for (const Stmt &s : b) {
    const char *p = pad.c_str();
    if (s.kind == Stmt::DECL) {
      const Var &v = g.vars[s.var];
      fprintf(f, "%s%s %s = %s;\n", p, TI[v.type].name, v.name.c_str(), emit(g, *s.e).c_str());
    } else if (s.kind == Stmt::ASSIGN) {
      fprintf(f, "%s%s = %s;\n", p, ref(g, s.var, s.ptr).c_str(), emit(g, *s.e).c_str());
    } else {
      fprintf(f, "%sif (%s) {\n", p, emit(g, *s.e).c_str());
      emit_block(g, s.a, ind + 1, f);
      if (s.has_else) {
        fprintf(f, "%s} else {\n", p);
        emit_block(g, s.b, ind + 1, f);
      }
      fprintf(f, "%s}\n", p);
    }
  }
}

struct Tally {
  long ops[OP_COUNT] = {}, nodes[6] = {}, stmts[3] = {};
  long expr_nodes = 0;
};
static void tally_expr(const Expr &e, Tally &t) {
  ++t.nodes[e.kind];
  ++t.expr_nodes;
  if (e.kind == Expr::UNARY || e.kind == Expr::BINARY) ++t.ops[e.op];
  for (auto &kid : e.k) tally_expr(*kid, t);
}
static void tally_block(const std::vector<Stmt> &b, Tally &t) {
  for (const Stmt &s : b) {
    ++t.stmts[s.kind];
    tally_expr(*s.e, t);
    tally_block(s.a, t);
    tally_block(s.b, t);
  }
}

static FILE *open_out(const std::string &dir, const char *name) {
  std::string path = dir + "/" + name;
  FILE *f = fopen(path.c_str(), "w");
  if (!f) {
    fprintf(stderr, "cannot write %s\n", path.c_str());
    exit(2);
  }
  return f;
}

static void json_arr(FILE *f, const char *key, const double *w, int n, const char *tail) {
  fprintf(f, "    \"%s\": [", key);
  for (int i = 0; i < n; ++i) fprintf(f, "%s%g", i ? ", " : "", w[i]);
  fprintf(f, "]%s\n", tail);
}

static void write_all(const Gen &g, const std::string &dir, uint64_t seed) {
  static const char *CAT[] = {"input", "mixed", "output", "local"};
  FILE *f = open_out(dir, "init.h");
  // The guard lets both files be compiled as one unit (used by reduction).
  fprintf(f, "/* yarpgen-fable seed %llu */\n#ifndef YARPGEN_INIT_H\n#define YARPGEN_INIT_H\n",
          (unsigned long long)seed);
  static const char *HDR[4] = {nullptr, "array", "vector", "valarray"};
  for (int kind = 1; kind < 4; ++kind)
    for (const Agg &a : g.aggs)
      if (!a.is_struct && a.akind == kind) {
        fprintf(f, "#include <%s>\n", HDR[kind]);
        break;
      }
  for (const Var &v : g.vars)
    if (v.cat != Var::LOCAL && v.agg < 0)
      fprintf(f, "extern %s%s %s; /* %s */\n", v.is_const ? "const " : "", TI[v.type].name,
              v.name.c_str(), CAT[v.cat]);
  for (const Agg &a : g.aggs) {
    const char *cq = a.is_const ? "const " : "";
    if (!a.is_struct) {
      fprintf(f, "extern %s%s; /* %s */\n", cq, array_decl(a).c_str(), CAT[a.cat]);
      continue;
    }
    fprintf(f, "struct S_%s {\n", a.name.c_str());
    for (size_t j = 0; j < a.members.size(); ++j) {
      const Var &v = g.vars[a.members[j]];
      if (v.bf)
        fprintf(f, "  %s m%zu : %d;\n", v.type == T_INT ? "signed int" : "unsigned int", j, v.bf);
      else
        fprintf(f, "  %s%s%s m%zu;\n", v.is_static ? "static " : "",
                v.is_static && v.is_const ? "const " : "", TI[v.type].name, j);
    }
    fprintf(f, "};\nextern %sstruct S_%s %s; /* %s */\n", cq, a.name.c_str(), a.name.c_str(),
            CAT[a.cat]);
  }
  for (const Ptr &p : g.ptrs) {
    const Var &t = g.vars[p.target];
    fprintf(f, "extern %s%s *%s;\n", t.is_const ? "const " : "", TI[t.type].name, p.name.c_str());
  }
  for (size_t i = 0; i < g.funcs.size(); ++i) fprintf(f, "void test_%zu(void);\n", i);
  fprintf(f, "#endif\n");
  fclose(f);

  f = open_out(dir, g.cxx ? "func.cpp" : "func.c");
  fprintf(f, "/* yarpgen-fable seed %llu */\n#include \"init.h\"\n", (unsigned long long)seed);
  for (size_t i = 0; i < g.funcs.size(); ++i) {
    fprintf(f, "\nvoid test_%zu(void) {\n", i);
    emit_block(g, g.funcs[i], 1, f);
    fprintf(f, "}\n");
  }
  fclose(f);

  f = open_out(dir, g.cxx ? "driver.cpp" : "driver.c");
  fprintf(f, "/* yarpgen-fable seed %llu */\n#include <stdio.h>\n#include \"init.h\"\n\n",
          (unsigned long long)seed);
  for (const Var &v : g.vars)
    if (v.cat != Var::LOCAL && v.agg < 0)
      fprintf(f, "%s%s %s = %s;\n", v.is_const ? "const " : "", TI[v.type].name, v.name.c_str(),
              init_lit(v.type, v.init).c_str());
  for (const Agg &a : g.aggs) {
    const char *cq = a.is_const ? "const " : "";
    if (a.is_struct)
      fprintf(f, "%sstruct S_%s %s = {", cq, a.name.c_str(), a.name.c_str());
    else
      fprintf(f, "%s%s = {", cq, array_decl(a).c_str());
    bool first = true;
    for (int id : a.members) {
      const Var &v = g.vars[id];
      if (v.is_static) continue;
      fprintf(f, "%s%s", first ? "" : ", ", init_lit(v.type, v.init).c_str());
      first = false;
    }
    fprintf(f, "};\n");
    for (size_t j = 0; j < a.members.size(); ++j) {
      const Var &v = g.vars[a.members[j]];
      if (v.is_static)
        fprintf(f, "%s%s S_%s::m%zu = %s;\n", cq, TI[v.type].name, a.name.c_str(), j,
                init_lit(v.type, v.init).c_str());
    }
  }
  for (const Ptr &p : g.ptrs) {
    const Var &t = g.vars[p.target];
    fprintf(f, "%s%s *%s = &%s;\n", t.is_const ? "const " : "", TI[t.type].name, p.name.c_str(),
            t.name.c_str());
  }
  fprintf(f, "\nstatic unsigned long long checksum;\n"
             "static void hash(unsigned long long v) {\n"
             "  checksum ^= v + 0x9e3779b97f4a7c15ULL + (checksum << 6) + (checksum >> 2);\n"
             "}\n\nint main(void) {\n");
  for (size_t i = 0; i < g.funcs.size(); ++i) fprintf(f, "  test_%zu();\n", i);
  for (int id : g.mixed) fprintf(f, "  hash((unsigned long long)%s);\n", g.vars[id].name.c_str());
  for (int id : g.outputs) fprintf(f, "  hash((unsigned long long)%s);\n", g.vars[id].name.c_str());
  fprintf(f, "  printf(\"%%llu\\n\", checksum);\n  return 0;\n}\n");
  fclose(f);

  f = open_out(dir, "expected.txt");
  fprintf(f, "%llu\n", (unsigned long long)g.checksum());
  fclose(f);

  Tally t;
  for (auto &fn : g.funcs) tally_block(fn, t);
  long types[T_COUNT] = {};
  for (const Var &v : g.vars) ++types[v.type];
  f = open_out(dir, "meta.json");
  fprintf(f, "{\n  \"seed\": %llu,\n  \"language\": \"%s\",\n  \"policies\": %s,\n",
          (unsigned long long)seed, g.cxx ? "c++" : "c", g.P.policies ? "true" : "false");
  long akinds[4] = {}, nstatic = 0;
  for (const Agg &a : g.aggs)
    if (!a.is_struct) ++akinds[a.akind];
  for (const Var &v : g.vars) nstatic += v.is_static;
  fprintf(f, "  \"array_kinds\": {\"c_array\": %ld, \"std_array\": %ld, \"std_vector\": %ld, "
             "\"std_valarray\": %ld},\n  \"static_members\": %ld,\n",
          akinds[0], akinds[1], akinds[2], akinds[3], nstatic);
  long nbf = 0, narr = 0, nstruct = 0;
  for (const Var &v : g.vars) nbf += v.bf != 0;
  for (const Agg &a : g.aggs) (a.is_struct ? nstruct : narr) += 1;
  fprintf(f, "  \"functions\": %zu,\n  \"variables\": %zu,\n  \"expr_nodes\": %ld,\n",
          g.funcs.size(), g.vars.size(), t.expr_nodes);
  fprintf(f, "  \"arrays\": %ld,\n  \"structs\": %ld,\n  \"bitfields\": %ld,\n"
             "  \"pointers\": %zu,\n  \"accesses_via_pointer\": %ld,\n",
          narr, nstruct, nbf, g.ptrs.size(), g.st.via_ptr);
  fprintf(f, "  \"stmts\": {\"decl\": %ld, \"assign\": %ld, \"if\": %ld},\n", t.stmts[0], t.stmts[1],
          t.stmts[2]);
  fprintf(f, "  \"nodes\": {\"const\": %ld, \"var\": %ld, \"unary\": %ld, \"binary\": %ld, "
             "\"ternary\": %ld, \"cast\": %ld},\n",
          t.nodes[0], t.nodes[1], t.nodes[2], t.nodes[3], t.nodes[4], t.nodes[5]);
  fprintf(f, "  \"ops\": {");
  for (int i = 0; i < OP_COUNT; ++i) fprintf(f, "%s\"%s\": %ld", i ? ", " : "", OP_NAME[i], t.ops[i]);
  fprintf(f, "},\n  \"rewrites\": {");
  for (int i = 0; i < OP_COUNT; ++i)
    fprintf(f, "%s\"%s\": %ld", i ? ", " : "", OP_NAME[i], g.st.rewrites[i]);
  fprintf(f, "},\n  \"var_types\": {");
  for (int i = 0; i < T_COUNT; ++i) fprintf(f, "%s\"%s\": %ld", i ? ", " : "", TI[i].name, types[i]);
  fprintf(f, "},\n  \"contexts\": {");
  for (int i = 0; i < C_COUNT; ++i)
    fprintf(f, "%s\"%s\": %ld", i ? ", " : "", CTX_NAME[i], g.st.ctx_started[i]);
  fprintf(f, "},\n  \"const_contexts\": %ld,\n  \"consts\": %ld,\n  \"consts_reused\": %ld,\n"
             "  \"cse_added\": %ld,\n  \"cse_reused\": %ld,\n",
          g.st.const_ctx, g.st.consts, g.st.const_reused, g.st.cse_added, g.st.cse_reused);
  fprintf(f, "  \"params\": {\n");
  const Params &P = g.P;
  json_arr(f, "stmt_w", P.stmt_w, 3, ",");
  json_arr(f, "node_w", P.node_w, 6, ",");
  json_arr(f, "unary_w", P.unary_w, 4, ",");
  json_arr(f, "binary_w", P.binary_w, 18, ",");
  json_arr(f, "leaf_w", P.leaf_w, 2, ",");
  json_arr(f, "read_w", P.read_w, 3, ",");
  json_arr(f, "dest_w", P.dest_w, 3, ",");
  json_arr(f, "vtype_w", P.vtype_w, T_COUNT, ",");
  json_arr(f, "cast_w", P.cast_w, T_COUNT, ",");
  json_arr(f, "ctype_w", P.ctype_w, 6, ",");
  json_arr(f, "ckind_w", P.ckind_w, 5, ",");
  json_arr(f, "cmod_w", P.cmod_w, 3, ",");
  json_arr(f, "ctx_w", P.ctx_w, C_COUNT, ",");
  json_arr(f, "constctx_w", P.constctx_w, 2, ",");
  fprintf(f, "    \"else_p\": %g, \"ctx_p\": %g, \"constctx_p\": %g, \"region_p\": %g,\n"
             "    \"region_len\": %d, \"cse_add_p\": %g, \"max_depth\": %d,\n"
             "    \"const_input_p\": %g, \"block_stmts\": %d\n  }\n}\n",
          P.else_p, P.ctx_p, P.constctx_p, P.region_p, P.region_len, P.cse_add_p, P.max_depth,
          P.const_input_p, P.block_stmts);
  fclose(f);
}

int main(int argc, char **argv) {
  uint64_t seed = 1;
  std::string dir = ".";
  bool policies = true, cxx = false;
  int stmts = 0;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--seed" && i + 1 < argc) seed = strtoull(argv[++i], nullptr, 10);
    else if (a == "-o" && i + 1 < argc) dir = argv[++i];
    else if (a == "--no-policies") policies = false;
    else if (a == "--stmts" && i + 1 < argc) stmts = atoi(argv[++i]);
    else if (a == "--std" && i + 1 < argc && (!strcmp(argv[i + 1], "c") || !strcmp(argv[i + 1], "c++")))
      cxx = !strcmp(argv[++i], "c++");
    else {
      fprintf(stderr,
              "usage: yarpgen [--seed N] [-o DIR] [--std c|c++] [--no-policies] [--stmts N]\n"
              "  --seed N         random seed (default 1); same seed, same test\n"
              "  -o DIR           existing output directory (default .)\n"
              "  --std c|c++      language of the test (default c); C++ adds bool, std::array,\n"
              "                   std::vector, std::valarray, .at() and static members\n"
              "  --no-policies    turn generation policies off (fixed, flat distributions)\n"
              "  --stmts N        number of statements (default: random, 60 to 300)\n");
      return a == "--help" || a == "-h" ? 0 : 2;
    }
  }
  Gen g(seed);
  g.cxx = cxx;
  if (!policies) g.P.without_policies();
  g.generate(stmts);
  write_all(g, dir, seed);
  return 0;
}
