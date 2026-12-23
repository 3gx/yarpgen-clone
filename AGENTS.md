# AGENTS.md

Guide for agents and humans working in this repository: a from-scratch
reimplementation of YARPGen, the random C/C++ program generator for compiler
testing described in `yarpgen-ooplsa-2020.pdf` (Livinskii, Babokin, Regehr,
OOPSLA 2020). The original task statement is `prompt.md`.

> **Status (2026-12-23):** everything described here exists and has been run,
> except where a section says otherwise. Results are in `reports/`. Section 9
> lists what is done, what is not, and what awaits the owner's decision.

## 1. Hard rules

These come from the repository owner and override everything else here.

1. **No peeking.** Implement from the paper only. Never read an existing
   YARPGen implementation: not the upstream repository, not the paper's links
   into it (rewrite script, bug lists), not the sibling directories
   `../yarpgen.git` and `../yarpgen-gold.git`, not the `yarpgen-reimpl` Docker
   image.
2. **arm64 Linux only.** No x86-64 targets, no cross-architecture emulation.
3. **Prebuilt compilers and tools only.** GCC, LLVM and every tool come from
   distribution packages. The only thing built from source is this project.
4. **Missing or inadequate package: stop and ask.** Do not build it. Find the
   root cause, explain why what exists is insufficient, propose a fix, and wait
   for approval.
5. **At most 8 parallel threads**, for builds and experiments alike. Docker has
   8 GB of memory and that will not be raised: if memory is short, lower the
   job count.
6. **All experiments run inside the container**, never on the macOS host.
7. **No test code leaves the machine.** Do not send generated or reduced tests
   to external services (Compiler Explorer was explicitly declined). Network
   use is limited to package downloads and looking up a compiler's own error
   text in the public GCC and LLVM bug trackers.
8. **Never file upstream bug reports.** Prepare them; the owner decides.
9. **Small reviewable commits**, local only. No remote, no push.
10. **Time-boxes.** The owner sets a wall-clock budget for each run of work.
    At the mark: stop, commit, report. Extending is the owner's decision,
    never yours. (First run: 1 hour, extended once by 1 hour.)

## 2. What YARPGen is and why it is valuable

YARPGen generates random programs for *differential testing*. Each program
prints a checksum of its global state. The same program built by different
compilers or optimization levels must print the same checksum. A different
checksum is a wrong-code bug; a compiler crash is an internal compiler error
(ICE).

This only works if two properties hold. Everything in the repo serves them.

- **No undefined behavior (UB), by construction.** A program with UB may
  legitimately print anything, so every UB slip is a false bug report. The
  paper avoids UB without runtime checks or wrapper functions, which would hide
  optimizable patterns from the compiler.
- **Diversity.** Tests drawn from one fixed distribution all look alike and
  stop finding bugs. *Generation policies* skew the distributions so that
  optimizations fire more often and in more varied ways.

## 3. How UB is avoided (paper §3.1–3.2)

**Static UB** is avoided by never emitting the construct: every variable is
initialized at its definition, expressions have no side effects (no `++`, `--`,
embedded or compound assignment, function calls), and there is no pointer
arithmetic and no preprocessor use in test code.

**Dynamic UB** (overflow, division, shifts) is avoided by interleaving
generation with concrete evaluation:

1. An expression tree is generated top-down.
2. It is type-checked bottom-up, applying C's integer promotions and usual
   arithmetic conversions, so the type of every subexpression is known.
3. It is evaluated bottom-up on concrete values. When an operation would be
   undefined, the operator is rewritten locally (table below) and re-evaluated.

Invariant: **when a node is analyzed, all of its subtrees are already
UB-free.** The rewrites never backtrack, never get stuck, and succeed on the
first try.

Concrete values are always known because:

- *input* globals are never written after initialization;
- *output* globals are never read by test code;
- *mixed* globals are read and written, and are tracked through assignments in
  execution order;
- code is loop-free, and the generator knows which branch every conditional
  takes.

The compiler under test must not know these values. Test functions live in one
translation unit; initial values, `main` and the checksum live in another.
**Never build tests with link-time or whole-program optimization**, or the
compiler will fold the whole test away.

### Rewrite rules (paper Table 1, normalized)

`MIN`/`MAX` are the limits of the operation's type after conversions.
Arithmetic never happens at `char` or `short` width. S = signed, U = unsigned.

| Operation | Unsafe when | Applies to | Replacement |
|---|---|---|---|
| `-a` | `a == MIN` | S | `+a` |
| `a + b` | result out of range | S | `a - b` |
| `a - b` | result out of range | S | `a + b` |
| `a * b` | result out of range, except `a == MIN && b == -1` | S | `a / b` |
| `a * b` | `a == MIN && b == -1` | S | `a - b` |
| `a / b`, `a % b` | `b == 0` | S, U | `a * b` |
| `a / b`, `a % b` | `a == MIN && b == -1` | S | `a - b` |
| `a << b`, `a >> b` | `b` negative, not `MIN` | `b` S | add a constant to `b` to land in the legal range |
| `a << b`, `a >> b` | `b == MIN` | `b` S | `a` |
| `a << b`, `a >> b` | `b` too large | any | subtract a constant from `b` to land in the legal range |
| `a >> b` | `MIN < a < 0` (implementation-defined) | `a` S | `(a + MAX) >> b` |
| `a >> b` | `a == MIN` (implementation-defined) | `a` S | `b` |

Legal shift counts, for `a` of width `W` after promotion:

- `a >> b`, and `a << b` with unsigned `a`: `0 <= b <= W - 1`.
- `a << b` with signed non-negative `a` whose highest set bit is at index `h`
  (`h = -1` for zero): `0 <= b <= W - 2 - h`, so no bit reaches the sign bit.
  This is the C rule; it is the strictest, so it is also safe for every C++
  standard.

Gap in the printed table: it has no row for left-shifting a *negative* signed
value, which is UB in C and before C++20. This implementation adds one: replace
`a` with `a + MAX` (as for `>>`), then apply the shift-count rules.

Every rule, the paper's and ours, must be checked by exhaustive evaluation at
small bit widths against an independent definition of UB. The paper did the
same at 4 bits and with Z3 at full width.

### Implementation-defined behavior the tests rely on

The paper relies on behavior that is common to all modern compilers for one
target. For AArch64 Linux:

- two's complement, LP64 (`int` 32 bits, `long` and `long long` 64 bits);
- conversion of an out-of-range value to a signed type wraps;
- **plain `char` is unsigned on AArch64 Linux**, so tests never use plain
  `char`, only `signed char` and `unsigned char`;
- right shift of negative values is avoided entirely (table above);
- C bit-fields use only `int` or `unsigned` with explicit signedness and a
  width below the base type's width, because GCC and Clang disagree on wider
  ones.

## 4. What gets generated (paper §3.2)

1. **Environment.** A type table of structs and arrays, built iteratively so
   later types can contain earlier ones; structs may have bit-fields. A symbol
   table of globals in the three categories above. Some inputs are `const`.
2. **Test functions.** One top-level block per function. A statement is a
   local declaration with an initializer, an assignment to an existing
   variable, or an `if` with one or two blocks, up to a nesting limit.
3. **Expressions.** A node is a unary, binary or ternary operator, a cast, a
   reused common subexpression, or a leaf: variable, struct member, array
   element, dereferenced pointer, constant. A depth limit forces leaves.
4. **Lowering** to C or C++. In C++, arrays may become C arrays, `std::array`,
   `std::vector` or `std::valarray`, accessed by `[]` or `.at()`.
5. **Three files per test.** A header with types and declarations, the test
   functions, and a driver that defines and initializes globals, calls the
   test functions, hashes every output and mixed global, and prints the
   checksum.

As implemented here:

- An array element or struct member is tracked as a variable of its own, and
  is always accessed with a constant index. Value tracking therefore never
  sees aggregates.
- Aggregates are not nested: no arrays of structs, no structs in structs.
- A pointer aims at one global object for the whole test and is never
  reassigned. The compiler under test cannot see where it points.
- C++ output (`--std c++`) adds `bool`, the four array representations,
  `.at()` and static members. Bit-fields keep the C restrictions in C++ too.

Out of scope, as in the paper's own evaluation: floating point, vectors and
loops (§3.5), and everything in the paper's limitations list (§3.6): pointer
arithmetic, function calls inside tests, enums, classes, templates, lambdas,
dynamic memory.

## 5. Generation policies (paper §3.3)

- **Contexts** restrict the operator set inside randomly chosen regions or
  subtrees, and may overlap:

  | Context | Operators |
  |---|---|
  | additive | `+`, `-`, unary `-` |
  | bitwise | `~`, `&`, `\|`, `^` |
  | logical | `&&`, `\|\|`, `!` |
  | multiplicative | `*`, `/` |
  | bitwise-shift | `~`, `&`, `\|`, `^`, `<<`, `>>` |
  | additive-multiplicative | `+`, `-`, unary `-`, `*`, `/` |

- **Constant policies.** Some subtrees have all leaves, or half of them, as
  constants. Constants favor small magnitudes, values near type limits, and
  contiguous runs of ones and zeros. A buffer of used constants is reused,
  also negated and complemented, everywhere except the logical context.
- **Common-subexpression buffer.** Generated subexpressions are stored and
  reused, to exercise CSE and value numbering.
- **Parameter shuffling.** At startup the probability distributions themselves
  are randomized (23 parameters in the paper), so one test may be 85% `char`
  variables and the next 3%.

Policies lower some optimization counters while raising most, so a fraction of
campaign runs must use `--no-policies` (the harness default is 20% of tests).
That switch also makes the paper's evaluation possible.

Every weight lives in `Params` in `src/yarpgen.cpp`. Shuffling multiplies each
weight by a random power of two between 1/8 and 8, and redraws the scalar
probabilities. The shuffled parameters are: statement kinds; `else`
probability; expression node kinds; unary operators; binary operators; leaf
kinds; which variables are read; where results are stored; variable types;
cast types; constant types; constant kinds; how reused constants are modified;
context start probability and context kinds; constant-context probability and
kinds; statement-region contexts and their length; how often subexpressions
are saved for reuse; maximum expression depth; share of `const` inputs; block
length; pointer use; bit-field share; and, for C++, array representation,
`.at()` use and static members. `meta.json` records the values of each test.

## 6. Environment

Host: Apple Silicon Mac. Experiments run in Docker (aarch64 Linux VM, 8 GB of
memory, CPU without SVE or SME). The image `yarpgen-fable:2026-12-23` is built
by `make image` from `docker/Dockerfile`: Debian unstable plus apt.llvm.org.
Everything in this table was verified inside the image.

| Need | Package | Version | Notes |
|---|---|---|---|
| LLVM trunk | `clang-24` | 24.0.0, commit `e0efca4b5626`, built 2026-12-23 | Release build: no assertions; `-mllvm -stats` prints "Statistics are disabled" |
| GCC trunk | `gcc-17`, `g++-17` | 17.0.0 20261212, `r17-7533-ga244c599f08` | `--enable-checking=yes,extra,rtl` |
| Sanitizers | `libclang-rt-24-dev`, `libubsan1`, `libasan8` | match the compilers | UBSan and ASan with both compilers; MSan works with Clang in this VM |
| Reducer | `cvise` | 2.12.0 | |
| Dynamic analysis | `valgrind` | 3.27.1 | callgrind runs both compilers |
| Debug symbols | `libllvm24-dbgsym` | matches the nightly | Debian packages none for GCC's `cc1` |
| Project build | `g++`, `cmake`, `ninja-build` | g++ 16.2.0 | Debian's default compiler builds this project |

Things to know:

- The image is built from live repositories, not from a dated snapshot.
  `/etc/yarpgen-image-packages.txt` inside it lists the exact versions.
  apt.llvm.org keeps only the latest nightly, so keep the image to reproduce
  a result; rebuilding later gives newer compilers.
- Layers that add packages pin them to the installed compiler versions, so
  they fail instead of silently upgrading the compiler under test.
- `-mcpu=native` resolves here to generic Armv8-A plus the detected features,
  for both compilers. Binaries built with it run in this VM.
- The largest tests make a single process peak at 2 to 3 GB of memory.
  Typical use is far lower, and 5 jobs have run for 25 minutes without
  trouble. Read `peak_child_rss_mb` in a summary before using 8.
- The 8-thread limit is across all running containers. `docker/run.sh` takes
  `YARPGEN_CPUS`; add up what is running before starting something else.

### Approved deviations from the paper

| Paper | Here | Root cause |
|---|---|---|
| x86-64 targets | AArch64 only | owner's constraint; host is arm64 |
| LLVM with assertions | packaged release build with the IR verifier (`-fverify-intermediate-code`) and the machine verifier (`-verify-machineinstrs`) switched on | no arm64 package of LLVM trunk has assertions; fewer LLVM crashes are detected |
| LLVM `-stats` counters | how often each pass changed the code (`-print-changed`) | statistics are compiled out of release builds |
| GCC counters | `-fdump-statistics`, as in the paper | works in the packaged build |
| Source coverage from instrumented compilers, compared with unit tests and SPEC | valgrind's callgrind on the packaged binaries, YARPGen only. LLVM: functions and lines by area. GCC: share of `cc1`'s machine instructions | nobody ships instrumented compilers; Debian ships no debug symbols for `cc1`; SPEC is licensed |
| Today's trunk | GCC snapshot up to two weeks old, LLVM about a day old | packaging cadence; confirming on live trunk was declined |
| tis-interpreter during reduction | sanitizers, MSan and strict warnings (section 7) | not packaged |
| Known-bug trigger counts (§4.2) | not reproduced | needs the paper's historical compilers |

## 7. Components

```
src/ir.h                 integer semantics at any bit width, UB detection, rewrite rules
src/yarpgen.cpp          generator: environment, statements, expressions, policies, emission
tests/test_rewrites.cpp  exhaustive check of the rules at 3 to 7 bits
harness/campaign.py      generate, compile, run, compare, classify the outcome
harness/reduce.py        C-Vise reduction with UB guards
harness/classify.py      bucket a failure by crash message or by the pass that hides it
harness/counters.py      optimization counters with and without policies
harness/coverage.py      coverage approximation with callgrind
harness/report.py        metrics report from results
harness/faulty_cc.py     deliberately broken compiler, for seeded faults
configs/                 default.json (C), cxx.json (C++), seeded.json (seeded faults)
docker/                  image recipe and run.sh
Makefile                 entry points: image, build, test, campaign, summary, counters, seeded
.claude/skills/yarpgen/  procedures for all of the above
reports/                 results
out/                     experiment output, git-ignored
```

The harness is Python with the standard library only.

**Generator contract.**

- Deterministic for a given seed and version. It uses its own random number
  generator and distributions, because the standard library's distributions
  differ between implementations, and it avoids floating-point library calls
  in choices.
- Never emits plain `char`.
- `Gen::finish` is the one place where a node gets its type, its value and
  its UB fix. Whatever builds a node must call it bottom-up, children first.
- Besides the three test files it writes the **predicted checksum**
  (`expected.txt`) and `meta.json` with the shuffled parameters and counts.
  The prediction stays out of the test itself so that reduction still works.
- The checksum hash uses unsigned arithmetic only.
- A not-taken branch is generated on a scratch copy of the state, which is
  then discarded. Its code is plausible if reduction later makes it live.
- An expression has at most 300 nodes per statement, and a subexpression
  saved for reuse at most 48. Reused subexpressions can contain each other;
  without the cap one test reached 238 MB of source.
- Adding an operator or type means adding its evaluation, its UB predicate,
  its rewrite, and its exhaustive test together.

**Harness contract.** Per worker: generate, compile with every configuration,
run, compare. Outcomes:

| Outcome | Meaning |
|---|---|
| `ok` | every build prints the predicted checksum |
| `ice` | a compiler crashed or printed an internal-error signature |
| `wrong_code` | a build disagrees with the prediction while the references agree with it |
| **`generator_bug`** | the code was rejected, both sanitizers fired, or every `-O0` build disagrees with the prediction |
| `sanitizer_disagreement` | one sanitizer fired and the other did not: generator bug or sanitizer bug |
| `resource` | timeout or out of memory; never reported as a compiler bug |

- A generator bug is the highest-priority defect in this repo: it means false
  positives.
- A failure is re-run once before it is believed.
- A compiler process is limited to 3 GB of address space.
- Results accumulate in the output directory; a later run continues after the
  highest recorded seed.
- **Never rebuild `build/` while a campaign runs.** The harness starts
  `build/yarpgen` for every test, so a rebuild silently switches generator
  versions mid-experiment. Build the version under test elsewhere and select
  it with `YARPGEN_BIN`.

**Reduction contract.** C-Vise makes syntactic edits and readily introduces
UB. The interestingness test written by `harness/reduce.py` rejects a
candidate unless all of these hold, and only then checks the bug:

- both files still include `init.h` and compile as one unit, so declarations
  agree across files (a mismatch is UB that no sanitizer sees);
- both compilers accept it with UB-related warnings as errors (implicit or
  missing declarations, uninitialized use, missing return, incompatible
  conversions, out-of-range constant shifts, format mismatches);
- it runs clean under UBSan and ASan built by GCC and by Clang, and under
  MSan built by Clang (valgrind if MSan does not work);
- GCC `-O0`, Clang `-O0` and the sanitizer builds print the same checksum;
- every step finishes within its timeout.

Never weaken a guard to make a reduction succeed.

## 8. Success metrics and where the results are

- **UB-freedom.** Over N tests, sanitizer reports and prediction mismatches
  must both be zero. Report N and the 95% upper bound 3/N.
- **Diversity, generator side.** Operator mix, its entropy within a test and
  its spread across tests, rewrite rates, reuse rates.
- **Diversity, compiler side (paper §4.3).** Optimization counters with and
  without policies over 30 repetitions. A 95% test puts each counter in
  better, worse or comparable; report the geometric mean of ratios. The paper
  got 1.2 for LLVM and 1.4 for GCC.
- **Coverage approximation** of the packaged compilers.
- **Campaign.** Tests run, failures per configuration, buckets, CPU-time split
  between generation and compilation (paper Table 7: generation under 5%).

`reports/results.md` is the written summary. `reports/metrics.md` is generated
by `harness/report.py` from the result files; regenerate it, do not edit it.

## 9. Status and what comes next

Done and exercised (2026-12-23, two hours of work):

- the container, the generator for C and C++, the exhaustive rule test;
- campaigns on both trunk compilers with zero generator bugs;
- the counter experiment for both compilers;
- reduction and classification, proven on seeded faults;
- the coverage approximation.

Known gaps, most useful first:

1. No assertions in LLVM. The IR and machine verifiers are on in the default
   matrices, but LLVM crash detection is still much weaker than in the paper.
2. Reduction and classification have only been exercised on seeded faults,
   because no real compiler bug has been found yet.
3. The counter experiment compares equal time slices, as the paper does, but
   tests differ in size between the two modes. A comparison at matched size
   has not been done.
4. The GCC wrong-code classifier turns optimization flags off one at a time.
   It is slow and blind to bugs outside optional passes.
5. Configurations for SVE are not tested: this CPU cannot run them and
   `qemu-user` is not in the image.
6. The Debian base is not pinned to a dated snapshot.
7. Generator breadth: constant array indexes only, no nested aggregates, no
   loops, floating point or vectors.

Waiting for the owner's decision:

- **GCC coverage by area.** Root cause: Debian packages no debug symbols for
  `cc1`. Proposal: measure on the packaged `gcc-snapshot` with
  `gcc-snapshot-dbgsym` instead (an older trunk snapshot, several GB), after
  checking that it does carry `cc1` symbols.
- **LLVM with assertions.** Root cause: no such arm64 package exists.
  Proposal, declined once: one assertions-enabled build of LLVM from source.
- **Longer campaigns.** One hour of testing found no compiler bug; the paper's
  finds came over two years.
