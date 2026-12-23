# YARPGen Reimplementation Guide

## Purpose

This repository contains a clean-room reimplementation of YARPGen based on
`yarpgen-ooplsa-2020.pdf`, *Random Testing for C and C++ Compilers with
YARPGen* by Vsevolod Livinskii, Dmitry Babokin, and John Regehr.

The two primary goals are:

1. Generate expressive C and C++ programs that are free of undefined behavior
   (UB), so compiler differences are not false positives caused by invalid
   tests.
2. Generate diverse programs that exercise scalar compiler optimizations and
   make optimization bugs easier to find.

The project also provides an automated differential-testing harness,
UB-preserving test-case reduction, controlled experiments, and reports on
correctness, diversity, and bug-hunting results.

## Source and clean-room constraints

- Use the paper in this repository as the source of YARPGen's design.
- Do not retrieve, inspect, copy, or consult an existing YARPGen implementation
  or its source history.
- General C/C++ standards, compiler documentation, and documentation for the
  testing and reduction tools are permitted.
- Document implementation choices where the paper does not specify exact data
  structures, probabilities, limits, or distributions. Do not claim bit-for-bit
  compatibility with the original project.

## Execution and dependency policy

These constraints are mandatory unless the user explicitly changes them.

### Target and containers

- Target **Linux/AArch64 (ARM64)** only.
- Run builds, tests, compiler experiments, reductions, and campaigns in Docker
  or another explicitly approved container environment.
- Use the compilers and tools packaged by the selected Linux distribution.
  Record the distribution, package versions, compiler versions, architecture,
  and relevant flags in experiment reports.
- Packaged releases are acceptable; do not claim that they are top-of-trunk.
- Do not build GCC, LLVM, or other third-party projects from source.
- Build only this repository's YARPGen reimplementation, its tests, and its own
  supporting code.

### Parallelism and resources

- Use no more than **4 parallel build jobs**, including nested build invocations.
- Use at most **8 concurrent workers** for generation, differential testing,
  reduction, and bug-hunting campaigns. Fewer workers are allowed when memory
  or reliability requires it.
- Do not run concurrent campaigns whose combined worker count exceeds 8.
- Bound campaigns by time or test count and preserve reproducible configuration
  and seeds.

### Missing or inadequate tools

If a distro-provided tool or compiler is missing or inadequate, stop the
affected part of the work and report back before obtaining or building an
outside replacement. The report must explain:

1. What capability is missing or inadequate.
2. Why the available distro package cannot perform the required task.
3. Why that capability is needed and which requirement it affects.
4. What alternatives were considered.
5. The proposed way forward, including expected resource and scope costs.

**Building any tool or dependency outside this repository's own code requires
explicit user approval, even when the build would happen inside Docker.** Do
not silently substitute a source build, an unofficial binary, or a non-distro
package. Continue unaffected work when it is safe and useful to do so.

No additional host tooling is currently required. Do not make host-wide changes
without explaining why they are necessary.

## Paper distillation

### Differential testing model

YARPGen targets two classes of compiler defects:

- **Internal compiler errors (ICEs):** a compiler crashes or fails to produce
  object code.
- **Wrong-code defects:** compilation succeeds, but the resulting program
  computes the wrong result.

Each generated test has a deterministic checksum. Compile and run the same
test with multiple compilers and option sets. A checksum difference is a
candidate wrong-code defect only after the generated test has passed UB and
reproducibility checks. A compiler crash is a candidate ICE after ruling out
resource exhaustion, timeouts, and infrastructure failures.

Use separate compilation for generated initialization/driver code and test
functions. This prevents whole-program propagation of known initial values
from optimizing away the computation. Disable LTO for the standard differential
configuration unless an experiment explicitly enables it.

### Generated program structure

The paper's core generator is loop-free and focuses on integer/scalar
optimizations. Its main elements are:

- Primitive signed and unsigned integer types, pointers, and C++ booleans.
- Composite arrays and structs, including language-appropriate bitfields.
- Global variables divided into:
  - **inputs:** read but never written after initialization;
  - **outputs:** written by test functions but not read by them;
  - **mixed:** both read and written.
- Local declarations, assignments, and nested conditionals.
- Side-effect-free expressions containing unary, binary, and ternary operators,
  casts, constants, variables, members, array elements, pointer dereferences,
  and reusable common subexpressions.
- A driver that invokes test functions, hashes output and mixed values, and
  prints the checksum.

Hash semantic values, including array elements and struct fields. Never hash
uninitialized storage or struct padding.

The generated expression language deliberately excludes embedded assignments,
function calls, increment/decrement, and other side effects. The final answer
must not depend on unspecified evaluation order.

### UB avoidance by construction

Static restrictions handle easy cases: initialize definitions, use valid types,
avoid forbidden constructs, and generate valid accesses. Dynamic-value hazards
require interleaved generation and analysis:

1. Generate expression trees top-down.
2. Type-check each expression bottom-up.
3. Evaluate and rewrite it bottom-up while tracking concrete values.
4. Maintain the invariant that every already-analyzed subtree is UB-free.
5. Analyze expressions in execution order, including the known paths of
   conditionals, short-circuit operators, and ternary expressions.

Concrete value tracking is possible because core generated functions are
loop-free. A local rewrite replaces an unsafe operation with a safe operation
and updates the tracked value; it does not need to preserve the meaning of an
operation that had no defined result.

Implement and test the paper's Table 1 rewrites for:

- Signed unary negation at the minimum representable value.
- Signed addition, subtraction, and multiplication overflow.
- Division and remainder by zero.
- Signed `MIN / -1` and `MIN % -1`.
- Negative and oversized shift counts.
- Signed left shifts whose result is not representable.
- Implementation-defined right shifts of negative signed values where the
  paper excludes them.

Never evaluate potentially undefined signed arithmetic in the host generator
to decide whether that arithmetic is safe. Use checked operations, a wider
representation when provably sufficient, or arbitrary-precision arithmetic.

Other mandatory safety properties include:

- No uninitialized reads.
- No null, dangling, or out-of-bounds pointer accesses.
- No invalid array indexing or object lifetime violations.
- No signed arithmetic overflow in generated code or its checksum calculation.
- No dependence on evaluation order, data races, or nondeterministic input.
- No hashing of padding or uninitialized bytes.

Sanitizers validate the generator; they do not replace generation-time safety
analysis.

### Generation policies

Generation policies deliberately skew random choices to increase diversity and
trigger optimization corner cases:

- **Operator contexts:** additive, multiplicative, additive-multiplicative,
  logical, bitwise, and bitwise-shift regions.
- **Constant policies:** all-constant or half-constant subtrees; small values;
  values near type limits; contiguous zero/one bit patterns; and reuse of prior
  constants, negations, and complements.
- **Common subexpressions:** buffer and reuse previously generated expressions.
- **Parameter shuffling:** randomly generate distributions for each test rather
  than using one fixed distribution for every test. Shuffle choices for types,
  leaves, assignment destinations, array representations, operators,
  statements, constants, common subexpressions, and contexts.

Policies should compose and should be configurable so controlled
policies-enabled versus policies-disabled experiments are possible.

### Deferred experimental features

Floating point, vectors, and loops are experimental in the paper and were not
used in its main evaluation. Implement the core loop-free integer generator
first. Do not add these features at the expense of the two primary goals.

## Implementation sequence

Proceed in small, reviewable stages:

1. **Foundation:** repository design, build files, container definitions,
   maintainer documentation, and a repository-specific development/experiment
   skill.
2. **Core IR and emission:** seeded randomness, configuration, types, symbols,
   expressions, statements, concrete values, and C/C++ test/header/driver
   emission.
3. **Safety analysis:** value tracking, control-flow-aware evaluation, checked
   arithmetic, Table 1 rewrites, and memory-safety construction rules.
4. **Expressiveness:** globals, locals, conditionals, arrays, structs,
   bitfields, pointers, and supported C++ representations.
5. **Generation policies:** contexts, constants, common subexpressions, and
   parameter shuffling.
6. **Automation:** parallel campaign harness, compiler/option matrices,
   timeouts, checksum comparison, crash detection, retries, cleanup, artifact
   capture, and failure classification.
7. **Reduction:** interestingness scripts and packaged reducers, with checks
   that preserve the original failure and reject UB introduced by reduction.
8. **Evaluation and reporting:** correctness, safety, diversity, optimization
   metrics supported by packaged compilers, and a bounded trial campaign.

Keep implementation commits small and understandable. Do not mix large
refactors, unrelated features, and experiment results into one commit.

## Verification gates

Every relevant stage should add tests, not rely only on end-to-end campaigns.

### Generator tests

- Unit tests for types, values, expressions, emission, configuration, and
  seeded reproducibility.
- Exhaustive small-width tests for arithmetic rewrite safety.
- Boundary tests at native type limits and for all shift classes.
- Property tests over many seeds and policy configurations.
- Compilation and execution tests for emitted C and C++ programs.
- Differential checks across available packaged compilers and optimization
  levels.
- UBSan and ASan runs using distro-provided support. Add other packaged
  dynamic or static checks when they provide useful independent coverage.

A sanitizer finding in an otherwise valid environment is a generator defect
until proven otherwise. Do not convert it into a compiler bug report without
careful analysis.

### Differential-testing rules

Use a configurable matrix including `-O0`, `-O2`, `-O3`, and appropriate ARM64
hardware-tuning flags. Record compilation status, execution status, timeout,
checksum, compiler diagnostics, and sanitized results.

Before preserving a candidate compiler defect:

- Reproduce it from a clean artifact.
- Check the generated program for UB.
- Check for resource exhaustion and nondeterminism.
- Ensure the failure persists across repeated attempts as appropriate.
- Preserve compiler versions, flags, seed, sources, and logs.

### Reduction rules

An interestingness test must simultaneously ensure that:

1. The original ICE or wrong-code signature remains present.
2. The candidate still compiles and runs as required for that signature.
3. The candidate does not introduce UB or sanitizer failures.
4. The result is not caused by timeouts, resource exhaustion, or stale files.

Reduction must never sacrifice UB freedom merely to make a test smaller.

## Evaluation and reporting

Report at least:

- Generation success and failure rates.
- Seed reproducibility and deterministic checksum behavior.
- Sanitizer findings and confirmed generator defects.
- Number of generated/compiled/run tests and infrastructure failures.
- Operator, type, statement, policy, and other structural diversity metrics.
- Policies-enabled versus policies-disabled comparisons under controlled,
  repeated configurations.
- Optimization counters or remarks when supported by the distro compilers.
- Candidate defects, deduplicated defects, reduced reproducers, and their final
  validation status.
- Campaign duration, worker count, compiler/package versions, flags, and
  hardware/container configuration.

Compiler source coverage requires instrumented compiler builds and is therefore
outside the current packaged-compiler-only scope. Do not claim to have performed
that experiment. If packaged compilers cannot expose a needed optimization
metric, follow the missing-tool escalation policy above.

A trial campaign is required, but discovering a new compiler defect cannot be
guaranteed. Report zero-findings campaigns honestly, including enough metrics
to distinguish weak testing from a successful but uneventful run.

Do not submit bugs externally without separate explicit approval.

## Documentation and maintenance

Keep the following current as implementation proceeds:

- `README.md`: build, configuration, generation, testing, reduction, and
  deployment instructions.
- `AGENTS.md`: design invariants, safety rules, workflows, and constraints.
- Repository-specific skill: repeatable maintenance and experimentation
  procedures.
- Evaluation reports: methodology, exact environment, metrics, limitations,
  and conclusions.

Large campaign outputs and temporary build products should remain outside
version control. Keep representative small reproducers, configurations, and
summarized results where they are useful for review and reproduction.
