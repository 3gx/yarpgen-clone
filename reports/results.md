# Results after the first two hours (2026-12-23)

This is the written summary. Every table in `reports/metrics.md` is generated
from the result files by `make report`; the numbers below are taken from it.

Compilers under test, both from packages, both on AArch64 Linux:

- GCC 17.0.0 trunk snapshot of 2026-12-12 (`r17-7533-ga244c599f08`), built
  with full internal checking (`yes,extra,rtl`);
- Clang 24.0.0 nightly of 2026-12-23 (commit `e0efca4b5626`), a release build
  without assertions.

## In one table

| Goal from `prompt.md` | Status | Evidence |
|---|---|---|
| Paper distilled into `AGENTS.md` and a skill | done | `AGENTS.md`, `.claude/skills/yarpgen/SKILL.md` |
| Working generator, easy to configure, run and deploy | done for C and C++ | `make image build test campaign` |
| Tests free of undefined behaviour | 17,067 tests, zero violations | section 1 |
| Diverse tests, with metrics | measured on both compilers | sections 2 and 3 |
| Trunk GCC and LLVM in a container | done with packaged builds (owner's decision) | `docker/Dockerfile` |
| Evaluation by the paper's methodology | counters done; coverage approximated | sections 2 and 3 |
| Trial bug-hunting campaign | done: 17,068 tests, no compiler bug found | section 4 |
| Reduction that keeps tests UB-free | done, proven on seeded faults | section 5 |

## 1. Freedom from undefined behaviour

Every test of every campaign was built at `-O0` by both compilers, plain and
with UBSan plus ASan, and each result was compared with the checksum the
generator predicted.

| Campaign | Generator | Tests | Sanitizer reports | Prediction mismatches at `-O0` |
|---|---|---|---|---|
| `out/campaign` | C, scalars only | 4,971 | 0 | 0 |
| `out/campaign2` | C, full generator | 7,403 | 0 | 0 |
| `out/campaign3` | C, full generator, IR verifier on | 2,762 | 0 | 0 |
| `out/campaign-cxx` | C++ | 821 | 0 | 0 |
| `out/campaign-cxx2` | C++, IR verifier on | 1,111 | 0 | 0 |

With zero violations in 17,067 tests, the 95% upper bound on the share of
tests with undefined behaviour is 0.018%.

The rewrite rules themselves are checked exhaustively: 932,976 operand
combinations at 3 to 7 bits, against a reference written independently of the
evaluator, with no failure. In `out/campaign2` about 82 of every 1000
operators in a test without policies had to be rewritten, and about 62 with
policies, so the rules are exercised constantly.

One rule goes beyond the paper's table: left-shifting a negative signed value
is undefined in C, and the printed table has no row for it.

## 2. Diversity

### What the generator produces

From `out/campaign2`, 5,914 tests with policies and 1,489 without
(`reports/metrics.md` has the full operator table):

| Metric | With policies | Without policies |
|---|---|---|
| Expression nodes per test | 4,445 | 4,603 |
| Operator entropy within one test (bits) | 3.01 | 4.25 |
| Operator entropy, all tests pooled (bits) | 4.01 | 4.26 |
| Spread of operator shares across tests | 0.063 | 0.005 |
| Reused subexpressions per test | 110 | 0 |
| Share of constants that are reused | 18% | 0% |

This is the effect the paper describes. Without policies every test uses
every operator in the same proportions, so all tests look alike. With
policies a single test is narrower, but tests differ from each other twelve
times more, and the pooled mix stays almost as broad.

### What the compilers do with it (paper section 4.3)

30 repetitions of 15 seconds per mode and compiler, `-O3`, final generator.
A counter is "better" when policies raise it with 95% confidence.

| Compiler | Counters | Policies better | Policies worse | Comparable | Geometric mean of ratios, equal time | Same, per test |
|---|---|---|---|---|---|---|
| GCC (`-fdump-statistics`) | 110 | 62 | 31 | 17 | 1.90 | 0.85 |
| Clang (passes that changed the code) | 73 | 49 | 13 | 11 | 1.57 | 0.75 |

The paper reports 1.4 for GCC and 1.2 for LLVM, measured per equal time.

Two things must be said plainly about these numbers.

- **The equal-time gain is mostly throughput.** Tests with and without
  policies have about the same number of expression nodes, but those with
  policies compile more than twice as fast, so more of them fit in a time
  slice (4,236 against 1,787 for GCC, 3,310 against 1,581 for Clang). Per
  test, policies trigger somewhat fewer events overall. A comparison at
  matched compile time has not been done.
- **The Clang measure is coarse.** The packaged Clang has its statistics
  compiled out, so the proxy counts one event each time a pass changes a
  function, however much it changed. Many of its "counters" simply track how
  many functions were compiled.

What policies clearly change is *which* optimizations fire. Selected GCC
counters, mean per repetition:

| Counter | With policies | Without | Ratio |
|---|---|---|---|
| `reassoc.Linearized` | 2,597 | 22 | 121 |
| `reassoc.Ops eliminated` | 280 | 2.4 | 117 |
| `reassoc.Constants eliminated` | 301 | 13 | 24 |
| `dom.Jumps threaded` | 931 | 114 | 8.2 |
| `ccp.Copies propagated` | 5,109 | 1,079 | 4.7 |
| `vrp.Statements folded` | 4,294 | 1,175 | 3.7 |
| `dom.Redundant expressions eliminated` | 1,972 | 920 | 2.1 |
| `fre.Eliminated` | 90,488 | 46,126 | 2.0 |
| `combine.successes` | 15,230 | 15,595 | 0.98 |
| `evrp.Statements folded` | 1,777 | 2,296 | 0.77 |
| `phiopt.factored out operation` | 330 | 725 | 0.46 |

Reassociation, which needs dense runs of one operator family, is almost never
triggered without operator contexts. Some counters go down, as in the paper,
which is why campaigns run a fifth of their tests without policies.

## 3. Coverage of the compilers (paper section 4.5, approximated)

The paper used compilers built with coverage instrumentation. That is not
possible with packaged compilers, so each compilation ran under valgrind's
callgrind. 24 tests of 80 statements at `-O3`:

| Compiler | Unit | Total | Executed |
|---|---|---|---|
| Clang, `libLLVM` | functions | 140,463 | 13,813 (9.8%) |
| Clang, `libLLVM` | source lines with code | 1,008,426 | 77,151 (7.7%) |
| GCC, `cc1` | machine instructions | 8,000,847 | 1,128,668 (14.1%) |

`libLLVM` holds the code generators of every target, not only AArch64, which
keeps its overall share low. By area:

| Area of `libLLVM` | Lines with code | Executed |
|---|---|---|
| InstCombine (peephole) | 16,856 | 34.0% |
| Vectorizers | 32,150 | 23.7% |
| Other code generation | 74,588 | 18.8% |
| Scalar transforms | 23,428 | 18.7% |
| SelectionDAG | 44,494 | 18.7% |
| Analysis | 31,999 | 16.8% |
| AArch64 backend | 61,949 | 12.3% |
| Other IR transforms | 50,677 | 6.4% |

Coverage saturates quickly: the first test executed 58,208 lines of `libLLVM`
and all 24 together 77,151. This matches the paper's conclusion that line
coverage says little about what a random generator stresses.

Limits: this is a small sample; line attribution in optimized binaries is
approximate; there are no branch or region numbers; and there is no
comparison with the compilers' own test suites or with SPEC. For GCC there is
no breakdown by area, because Debian packages no debug symbols for `cc1`.

## 4. Bug-hunting campaigns

| Campaign | Threads | Wall time | Tests | Configurations per test | Outcomes |
|---|---|---|---|---|---|
| `out/campaign` (C, scalars only) | 5 | 26 min | 4,971 | 10 | 4,970 ok, 1 resource |
| `out/campaign2` (C, full generator) | 4 | 45 min | 7,403 | 10 | 7,403 ok |
| `out/campaign3` (C, full generator, IR verifier on) | 3 | 22 min | 2,762 | 10 | 2,762 ok |
| `out/campaign-cxx` (C++) | 1 | 38 min | 821 | 8 | 821 ok |
| `out/campaign-cxx2` (C++, IR verifier on) | 5 | 10 min | 1,111 | 8 | 1,111 ok |

**No compiler bug was found.** That is the expected result for 7.8
thread-hours of testing: in the paper, 13 of 22 known LLVM bugs did not reappear within 72
hours on 32 threads, and its bug counts come from two years of campaigns.
Compilers have also been fuzzed heavily since.

The one `resource` outcome was the harness working as intended. An early
generator bug let reused subexpressions nest without limit, and one test grew
to 238 MB of source. Clang at `-O0` hit the 3 GB memory limit on it; GCC
compiled it. It was recorded as a resource event, not a compiler bug, and
expressions are now capped.

Where the CPU time goes (`out/campaign2`): the generator takes 0.14%, running
the tests 0.73%, and the compilers the rest. GCC's sanitizer build alone takes
24%. The paper reports under 5% for generation.

Two weaknesses of these campaigns:

- Clang has no assertions, so most of the internal errors the paper caught
  would pass silently here. Its IR and machine verifiers are now on in the
  default matrices; the first two C campaigns and the first C++ campaign ran
  with the machine verifier only.
- The GCC snapshot is 11 days older than trunk.

## 5. Reduction and classification

No real failure was available, so the pipeline was proven on a deliberately
broken compiler (`harness/faulty_cc.py`): one variant compiles `%` as `/`,
the other "crashes" on a line containing both `<<` and `%`.

| Seeded fault | Found by the campaign | Fingerprint | Reduction | Time, 3 threads |
|---|---|---|---|---|
| crash (C) | 29 of 45 tests | `internal compiler error: in fold_shift_of_modulo` | 17,392 to 239 bytes | 4.5 min |
| wrong code (C) | 26 of 45 tests | "no single optimization flag hides it" (correct: the fault is not in a pass) | 9,912 to 275 bytes | 4 min |
| wrong code (C++) | 15 of 30 tests | the same | 9,129 to 367 bytes | under 10 min, with the campaign and classification |

The reduced wrong-code test is what a bug report needs:

```c
/* func.c */
#include "init.h"
void test_0(void) { mx_20 = in_15 % 1073741823; }
```

The C++ one came down to `void test_1() { out_29 = a_1[0] % mx_21; }`.

During reduction every candidate had to pass all guards before the bug was
even looked at: UB-related warnings as errors with both compilers, UBSan and
ASan with both, MSan with Clang, agreement of all `-O0` builds, and
compilation of both files as one unit. MSan works in this environment, so the
valgrind fallback was not needed.

## 6. Not done, and decisions for the owner

Not done:

- reduction and classification of a *real* compiler bug;
- a counter comparison at matched test size;
- SVE configurations (this CPU cannot run them);
- pinning the Debian base to a dated snapshot;
- the paper's experimental features: loops, floating point, vectors.

Decisions for the owner (root cause and proposal for each are in `AGENTS.md`,
section 9):

1. GCC coverage by area needs debug symbols that Debian does not package for
   `cc1`. The packaged `gcc-snapshot` with its debug symbols may do, at the
   cost of an older snapshot and several GB.
2. LLVM crash detection needs assertions, which no arm64 package offers.
3. Whether to run longer campaigns. The harness continues an existing
   campaign with fresh seeds: `make campaign MINUTES=...`.

## 7. Reproducing

```
make image build test
make campaign MINUTES=45 JOBS=4 OUT=out/campaign2
make campaign CONFIG=configs/cxx.json MINUTES=38 JOBS=1 OUT=out/campaign-cxx
make counters JOBS=3
make coverage JOBS=3
make seeded
make report
```

Run these one after another, or add up their threads to stay within 8.
