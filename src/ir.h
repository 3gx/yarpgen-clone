// Core integer semantics: evaluation with undefined-behaviour detection and
// the rewrite rules that remove it (paper Table 1, see AGENTS.md section 3).
//
// Everything here is parametric in bit width, so tests/test_rewrites.cpp can
// check every rule exhaustively at small widths.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define CHECK(c)                                                              \
  do {                                                                        \
    if (!(c)) {                                                               \
      fprintf(stderr, "internal error: %s at %s:%d\n", #c, __FILE__, __LINE__); \
      abort();                                                                \
    }                                                                         \
  } while (0)

typedef __int128 i128;
typedef unsigned __int128 u128;

// Width and signedness of an integer type. Values are kept as mathematical
// integers inside the type's range.
struct Desc {
  int bits;
  bool sgn;
};

inline i128 tmax(Desc d) {
  return d.sgn ? (((i128)1 << (d.bits - 1)) - 1) : (((i128)1 << d.bits) - 1);
}
inline i128 tmin(Desc d) { return d.sgn ? -((i128)1 << (d.bits - 1)) : (i128)0; }
inline bool fits(Desc d, i128 v) { return v >= tmin(d) && v <= tmax(d); }

// Conversion to type d: reduce modulo 2^bits (two's complement).
inline i128 wrap(Desc d, i128 v) {
  u128 mask = ((u128)1 << d.bits) - 1;
  i128 r = (i128)((u128)v & mask);
  if (d.sgn && r > tmax(d)) r -= ((i128)1 << d.bits);
  return r;
}

enum Op {
  U_PLUS, U_NEG, U_BITNOT, U_LOGNOT,
  B_ADD, B_SUB, B_MUL, B_DIV, B_MOD, B_AND, B_OR, B_XOR, B_SHL, B_SHR,
  B_LT, B_GT, B_LE, B_GE, B_EQ, B_NE, B_LAND, B_LOR,
  OP_COUNT
};

// Each eval_* returns false when the operation is undefined (or, for a right
// shift of a negative value, implementation-defined and therefore avoided).
// Operands are already converted to the type the operation is performed in.

inline bool eval_unary(Op op, Desc d, i128 a, i128 &out) {
  switch (op) {
    case U_PLUS: out = a; return true;
    case U_NEG:
      if (d.sgn) {
        if (a == tmin(d)) return false;
        out = -a;
        return true;
      }
      out = wrap(d, -a);
      return true;
    case U_BITNOT: out = wrap(d, ~a); return true;
    default: CHECK(!"not an arithmetic unary operator"); return false;
  }
}

inline bool eval_arith(Op op, Desc d, i128 a, i128 b, i128 &out) {
  switch (op) {
    case B_ADD: case B_SUB: case B_MUL: {
      if (!d.sgn) {
        u128 ua = (u128)a, ub = (u128)b;
        u128 r = op == B_ADD ? ua + ub : op == B_SUB ? ua - ub : ua * ub;
        out = wrap(d, (i128)r);
        return true;
      }
      i128 r = op == B_ADD ? a + b : op == B_SUB ? a - b : a * b;
      if (!fits(d, r)) return false;
      out = r;
      return true;
    }
    case B_DIV: case B_MOD:
      if (b == 0) return false;
      if (d.sgn && a == tmin(d) && b == -1) return false;
      out = op == B_DIV ? a / b : a % b;
      return true;
    case B_AND: out = a & b; return true;
    case B_OR: out = a | b; return true;
    case B_XOR: out = a ^ b; return true;
    default: CHECK(!"not an arithmetic binary operator"); return false;
  }
}

inline int highest_bit(i128 a) {
  int h = -1;
  while (a > 0) {
    a >>= 1;
    ++h;
  }
  return h;
}

// Largest legal shift count. `a` must already be non-negative if signed.
// For a signed left shift no set bit may reach the sign bit (the C rule, which
// is the strictest across C and C++ standards).
inline int shift_limit(Op op, Desc da, i128 a) {
  if (op == B_SHL && da.sgn && a > 0) return da.bits - 2 - highest_bit(a);
  return da.bits - 1;
}

// da is the promoted type of the left operand; b is the count's value.
inline bool eval_shift(Op op, Desc da, i128 a, i128 b, i128 &out) {
  if (b < 0 || b >= da.bits) return false;
  if (da.sgn && a < 0) return false;
  if (b > shift_limit(op, da, a)) return false;
  if (op == B_SHL)
    out = wrap(da, (i128)((u128)a << (int)b));
  else
    out = a >> (int)b;
  return true;
}

// ---- Rewrites ----

// Replacement for an arithmetic operator that would be undefined on (a, b).
inline Op rewrite_arith(Op op, Desc d, i128 a, i128 b) {
  switch (op) {
    case B_ADD: return B_SUB;
    case B_SUB: return B_ADD;
    case B_MUL: return (a == tmin(d) && b == -1) ? B_SUB : B_DIV;
    case B_DIV: case B_MOD: return b == 0 ? B_MUL : B_SUB;
    default: CHECK(!"no rewrite for this operator"); return op;
  }
}

// Replacement for unary minus on MIN.
inline Op rewrite_unary(Op) { return U_PLUS; }

// What to do with `a << b` or `a >> b`.
struct ShiftPlan {
  enum Kind { KEEP, USE_LEFT, USE_RIGHT, FIX } kind = KEEP;
  bool fix_left = false;        // replace a by (a + MAX)
  bool fix_count = false;       // move the count to `target`
  int target = 0;
  bool count_add = false;       // count becomes (b + c), otherwise (b - c)
  i128 c = 0;
  bool count_as_const = false;  // c does not fit b's type: use the constant `target`
};

// pick(n) must return a value in [0, n].
template <class Pick>
ShiftPlan plan_shift(Op op, Desc da, i128 a, Desc db, i128 b, Pick pick) {
  ShiftPlan p;
  if (db.sgn && b == tmin(db)) {
    p.kind = ShiftPlan::USE_LEFT;
    return p;
  }
  i128 a2 = a;
  if (da.sgn && a < 0) {
    if (a == tmin(da)) {
      p.kind = ShiftPlan::USE_RIGHT;
      return p;
    }
    p.fix_left = true;
    a2 = a + tmax(da);
  }
  int lim = shift_limit(op, da, a2);
  if (b < 0 || b > lim) {
    p.fix_count = true;
    p.target = pick(lim);
    if (b < 0) {
      p.count_add = true;
      p.c = p.target - b;
      if (p.c > tmax(db)) p.count_as_const = true;
    } else {
      p.c = b - p.target;
    }
  }
  if (p.fix_left || p.fix_count) p.kind = ShiftPlan::FIX;
  return p;
}
