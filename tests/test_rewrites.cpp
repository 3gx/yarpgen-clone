// Exhaustive check of the UB rewrite rules at small bit widths.
//
// The reference below is written independently of src/ir.h, straight from
// the C rules, on plain long long values (widths here are at most 7 bits).
// For every pair of operand values it checks that
//   * the evaluator agrees with the reference on what is defined and on the
//     result, and
//   * whenever an operation is undefined, the rewrite produces something
//     that the reference says is defined.
#include "ir.h"

typedef long long ll;

static ll lo(Desc d) { return d.sgn ? -(1LL << (d.bits - 1)) : 0; }
static ll hi(Desc d) { return d.sgn ? (1LL << (d.bits - 1)) - 1 : (1LL << d.bits) - 1; }
static ll mod(Desc d, ll v) {
  ll m = 1LL << d.bits;
  v %= m;
  if (v < 0) v += m;
  return v;
}

// Reference: is `a op b` defined in type d, and what is its value?
static bool ref_arith(Op op, Desc d, ll a, ll b, ll &out) {
  ll r;
  switch (op) {
    case B_ADD: r = a + b; break;
    case B_SUB: r = a - b; break;
    case B_MUL: r = a * b; break;
    case B_DIV: case B_MOD:
      if (b == 0) return false;
      if (d.sgn && a == lo(d) && b == -1) return false;
      r = op == B_DIV ? a / b : a % b;
      break;
    default: return false;
  }
  if (d.sgn) {
    if (r < lo(d) || r > hi(d)) return false;
    out = r;
  } else {
    out = mod(d, r);
  }
  return true;
}

static bool ref_shift(Op op, Desc da, ll a, ll b, ll &out) {
  if (b < 0 || b >= da.bits) return false;
  if (da.sgn && a < 0) return false;  // UB for <<, avoided for >>
  if (op == B_SHL) {
    ll r = a * (1LL << b);
    if (da.sgn) {
      if (r > hi(da)) return false;
      out = r;
    } else {
      out = mod(da, r);
    }
  } else {
    out = a / (1LL << b);
  }
  return true;
}

static long checked = 0, rewritten = 0, failures = 0;

static void fail(const char *what, Op op, Desc d, ll a, ll b) {
  if (++failures <= 20)
    fprintf(stderr, "FAIL %s: op=%d bits=%d sgn=%d a=%lld b=%lld\n", what, (int)op,
            d.bits, (int)d.sgn, a, b);
}

static void test_arith(Desc d) {
  const Op ops[] = {B_ADD, B_SUB, B_MUL, B_DIV, B_MOD};
  for (Op op : ops)
    for (ll a = lo(d); a <= hi(d); ++a)
      for (ll b = lo(d); b <= hi(d); ++b) {
        ++checked;
        ll want;
        i128 got;
        bool ref_ok = ref_arith(op, d, a, b, want);
        bool ok = eval_arith(op, d, a, b, got);
        if (ok != ref_ok) { fail("definedness", op, d, a, b); continue; }
        if (ok) {
          if ((ll)got != want) fail("value", op, d, a, b);
          continue;
        }
        ++rewritten;
        Op op2 = rewrite_arith(op, d, a, b);
        if (!ref_arith(op2, d, a, b, want)) { fail("rewrite still undefined", op, d, a, b); continue; }
        if (!eval_arith(op2, d, a, b, got) || (ll)got != want) fail("rewrite value", op, d, a, b);
      }
  // unary minus
  for (ll a = lo(d); a <= hi(d); ++a) {
    ++checked;
    i128 got;
    bool ref_ok = !(d.sgn && a == lo(d));
    bool ok = eval_unary(U_NEG, d, a, got);
    if (ok != ref_ok) { fail("neg definedness", U_NEG, d, a, 0); continue; }
    if (ok) {
      ll want = d.sgn ? -a : mod(d, -a);
      if ((ll)got != want) fail("neg value", U_NEG, d, a, 0);
    } else {
      ++rewritten;
      if (!eval_unary(rewrite_unary(U_NEG), d, a, got) || (ll)got != a) fail("neg rewrite", U_NEG, d, a, 0);
    }
  }
}

static void test_shift(Desc da, Desc db) {
  const Op ops[] = {B_SHL, B_SHR};
  for (Op op : ops)
    for (ll a = lo(da); a <= hi(da); ++a)
      for (ll b = lo(db); b <= hi(db); ++b)
        for (int mode = 0; mode < 3; ++mode) {  // pick the lowest, highest, middle count
          ++checked;
          auto pick = [&](int n) { return mode == 0 ? 0 : mode == 1 ? n : n / 2; };
          ShiftPlan p = plan_shift(op, da, a, db, b, pick);
          ll want;
          i128 got;
          if (p.kind == ShiftPlan::KEEP) {
            if (!ref_shift(op, da, a, b, want)) { fail("kept an undefined shift", op, da, a, b); continue; }
            if (!eval_shift(op, da, a, b, got) || (ll)got != want) fail("shift value", op, da, a, b);
            continue;
          }
          if (ref_shift(op, da, a, b, want)) { fail("rewrote a defined shift", op, da, a, b); continue; }
          ++rewritten;
          if (p.kind != ShiftPlan::FIX) continue;  // the shift is dropped entirely
          ll a2 = a, cnt = b;
          if (p.fix_left) {
            // (a + MAX) must itself be defined in a's signed type
            if (!ref_arith(B_ADD, da, a, hi(da), a2)) { fail("left fix overflows", op, da, a, b); continue; }
          }
          if (p.fix_count) {
            if (p.count_as_const) {
              cnt = p.target;
            } else {
              ll c = (ll)p.c;
              if (c <= 0 || c > hi(db)) { fail("count constant out of range", op, da, a, b); continue; }
              if (!ref_arith(p.count_add ? B_ADD : B_SUB, db, b, c, cnt)) { fail("count fix undefined", op, da, a, b); continue; }
              if (cnt != p.target) { fail("count fix misses target", op, da, a, b); continue; }
            }
          }
          if (!ref_shift(op, da, a2, cnt, want)) { fail("fixed shift still undefined", op, da, a, b); continue; }
          if (!eval_shift(op, da, a2, cnt, got) || (ll)got != want) fail("fixed shift value", op, da, a, b);
        }
}

int main() {
  for (int bits = 3; bits <= 7; ++bits)
    for (int s = 0; s < 2; ++s) test_arith(Desc{bits, s != 0});
  for (int ba = 3; ba <= 6; ++ba)
    for (int sa = 0; sa < 2; ++sa)
      for (int bb = 3; bb <= 7; ++bb)
        for (int sb = 0; sb < 2; ++sb) test_shift(Desc{ba, sa != 0}, Desc{bb, sb != 0});
  printf("rewrite rules: %ld cases checked, %ld needed a rewrite, %ld failures\n", checked,
         rewritten, failures);
  return failures ? 1 : 0;
}
