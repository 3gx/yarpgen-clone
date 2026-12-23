# AGENTS.md

Guide for agents and humans working in this repository: a from-scratch
reimplementation of YARPGen, the random C/C++ program generator for compiler
testing described in `yarpgen-ooplsa-2020.pdf` (Livinskii, Babokin, Regehr,
OOPSLA 2020). The original task statement is `prompt.md`.

> **Status (2026-12-23):** written before any code exists, as the design
> contract for the owner's review. Sections marked *planned* describe intent.
> Update them as code lands, and delete this note once they match reality.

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
10. **Budget:** the first run of work is limited to 1 hour of wall-clock time
    in total. At the mark, stop and report. Extend only if the owner says so
    (section 9).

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
campaign runs must use `--no-policies`. That switch also makes the paper's
evaluation possible.

## 6. Environment

Host: Apple Silicon Mac. Experiments run in Docker (aarch64 Linux VM, 8 GB
memory, CPU without SVE or SME). Base image: Debian unstable pinned to a dated
snapshot, plus the apt.llvm.org repository. Versions as of 2026-12-23, to be
confirmed when the image is built:

| Need | Package | Version | Notes |
|---|---|---|---|
| LLVM trunk | `clang-24` (apt.llvm.org nightly) | commit `0e1c622cc690`, 2026-12-22 | Release build, **no assertions, no `-stats`** |
| GCC trunk | `gcc-17` (Debian unstable) | snapshot 2026-12-12 | `--enable-checking=yes,extra,rtl` |
| Sanitizers | `libclang-rt-24-dev`, `libubsan1`, `libasan8` | match the compilers | MSan is Clang-only |
| Reducer | `cvise` 2.12.0 (`creduce` 2.11.0 as fallback) | | |
| Debug symbols | `libllvm24-dbgsym`, `gcc-17-aarch64-linux-gnu-dbgsym` | | for the coverage approximation |
| Other | `valgrind` 3.27, `z3` 4.13, `cmake`, `ninja-build`, `python3` 3.14 | | |

apt.llvm.org does not keep old nightlies. To reproduce a result, keep the dated
image; rebuilding it later gives a newer compiler.

### Approved deviations from the paper

| Paper | Here | Root cause |
|---|---|---|
| x86-64 targets | AArch64 only | owner's constraint; host is arm64 |
| LLVM with assertions | packaged release build, with the verifiers that exist in release builds switched on | no arm64 package of LLVM trunk has assertions; fewer LLVM crashes will be detected |
| LLVM `-stats` counters | per-pass "pass changed the code" counts, plus function execution counts from valgrind | statistics are compiled out of release builds |
| GCC counters | `-fdump-statistics`, as in the paper | works in the packaged build |
| Source coverage from instrumented compilers, compared with unit tests and SPEC | function and line execution on packaged binaries via valgrind and debug symbols, YARPGen only | nobody ships instrumented compilers; SPEC is licensed |
| Today's trunk | GCC snapshot up to two weeks old, LLVM about a day old | packaging cadence; confirming on live trunk was declined |
| tis-interpreter during reduction | sanitizers and strict warnings (section 7) | not packaged |
| Known-bug trigger counts (§4.2) | not reproduced | needs the paper's historical compilers |

## 7. Components (*planned*)

```
src/        generator, C++20, no third-party dependencies
tests/      rewrite-rule exhaustive check, evaluator and lowering tests
harness/    Python (standard library and distro packages only):
            campaign runner, classifier, reducer, metrics, report
docker/     Dockerfile and wrapper scripts
configs/    compiler and option matrices
reports/    generated reports, markdown plus JSON
.claude/skills/   procedures: run a campaign, triage, reduce, evaluate
out/        campaign output, git-ignored
```

**Generator contract.**

- Deterministic for a given seed and version. It uses its own random number
  generator and distributions, because the standard library's distributions
  differ between implementations.
- Never emits plain `char`.
- Besides the three test files it writes the **predicted checksum** and a JSON
  record of shuffled parameters and operator, type and rewrite counts. The
  prediction stays out of the test itself so that reduction still works.
- The checksum hash uses unsigned arithmetic only.
- A not-taken branch is generated on a scratch copy of the state, which is
  then discarded. Its code is plausible if reduction later makes it live.
- Adding an operator or type means adding its evaluation, its UB predicate,
  its rewrite, and its exhaustive test together.

**Harness contract.** Per worker: generate, compile with every configuration,
run, compare. Outcomes:

| Outcome | Meaning |
|---|---|
| ok | all checksums equal the prediction |
| ICE | compiler crashed or printed an internal-error signature |
| wrong code | an optimized build disagrees with the reference |
| **generator bug** | prediction differs from both `-O0` builds, or a sanitizer fires |
| resource | timeout or out of memory; never reported as a compiler bug |

A generator bug is the highest-priority defect in this repo: it means false
positives. Failures are re-run before being believed. Crashes are bucketed by
normalized error message; wrong-code bugs by the pass whose removal hides them
(`-opt-bisect-limit` for LLVM). The tuned configuration uses `-mcpu=native`,
resolved once in the container and recorded as explicit flags.

**Reduction contract.** C-Vise makes syntactic edits and readily introduces
UB. The interestingness test must reject a candidate unless all of these hold,
and only then check that the bug still reproduces:

- it compiles with both compilers under strict warnings-as-errors (implicit or
  missing declarations, uninitialized use, missing return, incompatible
  conversions, out-of-range constant shifts and indexes);
- it runs clean under UBSan and ASan built by GCC and by Clang, and under MSan
  built by Clang (uninitialized reads);
- GCC `-O0` and Clang `-O0` print the same checksum;
- declarations agree across the files (checked by compiling them as one unit),
  since a mismatch is UB that no sanitizer sees;
- every step finishes within its timeout.

## 8. Success metrics and the report

- **UB-freedom.** Over N tests: sanitizer reports and prediction mismatches
  must both be zero. Report N and the 95% upper bound 3/N.
- **Diversity, generator side.** Operator, type and statement histograms,
  their spread across tests, rewrite rates, reuse rates.
- **Diversity, compiler side (paper §4.3).** Optimization counters with and
  without policies over 30 repetitions. A 95% test puts each counter in
  better, worse or comparable; report the geometric mean of ratios. The paper
  got 1.2 for LLVM and 1.4 for GCC.
- **Coverage approximation** per compiler area: scalar and peephole passes,
  instruction selection, AArch64 backend.
- **Campaign.** Tests run, failures per configuration, buckets, CPU-time split
  between generation and compilation (paper Table 7: generation under 5%).

## 9. First time-box: 1 hour total, then the owner decides

The first run of work is limited to **1 hour of wall-clock time in total**.
The clock starts at the owner's go-ahead and covers everything: image,
implementation, experiments, report. At the one-hour mark, stop, commit, and
report what exists and what was measured. **Whether to extend is the owner's
decision.** Never extend on your own.

One hour does not fit the whole project. Work goes in this order, and whatever
is unfinished at the mark is reported as unfinished:

1. **Container image** with the packaged GCC 17 and Clang 24. It builds in the
   background from the first minute.
2. **Generator core, C output.** Integer scalars as input, output and mixed
   globals and as locals; the full integer operator set, casts and the ternary
   operator; `if`/`else`; the rewrite rules with their exhaustive test; the
   driver, the checksum and the predicted checksum. Target: by 0:30.
3. **Generation policies** with `--no-policies`: contexts, special constants,
   the constant buffer, the common-subexpression buffer, parameter shuffling.
   Target: by 0:40.
4. **Minimal harness.** Generate, compile with both compilers at `-O0`, `-O2`
   and `-O3`, run, compare with the prediction; sanitizer builds to measure
   UB-freedom; at most 8 jobs. Target: by 0:48.
5. **Short measurements.** UB-freedom numbers and a bug-hunting run of about
   8 minutes on 8 threads. If time remains, GCC optimization counters with and
   without policies on a small sample. Stop at 0:56.
6. **Short report and commit** by 1:00.

Not expected to fit. If the owner extends, these come next, in this order:

1. reduction scripts with their sanitizer guards, the classifier, and a proof
   of the pipeline on seeded faults (a wrapper compiler that deliberately
   miscompiles or "crashes" on a chosen pattern);
2. the full counter experiment: 30 repetitions, both compilers;
3. arrays, structs, bit-fields and pointers;
4. a longer bug-hunting campaign;
5. C++ output, including container lowering;
6. the valgrind coverage approximation;
7. the skill and the README.

The harness must make extension cheap: a later run continues with fresh seeds
and adds to the same results, with no repeated work.
