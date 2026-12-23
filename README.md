# Clean-room YARPGen reimplementation

This repository reimplements the core ideas in the supplied OOPSLA 2020
YARPGen paper without consulting the original implementation. The focus is
UB-free C/C++ test generation, generation diversity, differential compiler
testing, and safe reduction on Linux/AArch64.

Read `AGENTS.md` for binding development, dependency, safety, and resource
rules. The core generator, differential campaign harness, safe reduction, and
policy evaluation are functional; current limits are documented below.

For a complete container image build, project build, and test run, use:

```sh
scripts/check.sh
```

The script caps compilation at four jobs and CTest at eight workers. Set
`BUILD_DIR` or `BUILD_TYPE` to override those CMake defaults.

## Container

Ubuntu 24.04 supplies GCC, Clang/LLVM, CMake, Ninja, Python, C-Reduce,
sanitizers, Gcovr, and Valgrind. No compiler or third-party source build is
performed.

```sh
docker compose -f docker/compose.yaml build
docker compose -f docker/compose.yaml run --rm yarpgen bash
```

The container is ARM64, has no runtime network access, mounts this repository
at `/work`, and is capped at eight CPUs. Nested builds must still be invoked
with at most four jobs.

To record the actual toolchain used for an experiment:

```sh
docker compose -f docker/compose.yaml run --rm \
  yarpgen bash scripts/tool-versions.sh
```

## Build and test this project

```sh
docker compose -f docker/compose.yaml run --rm yarpgen \
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
docker compose -f docker/compose.yaml run --rm yarpgen \
  cmake --build build -j4
docker compose -f docker/compose.yaml run --rm yarpgen \
  ctest --test-dir build -j8 --output-on-failure
```

## Generate a test

```sh
docker compose -f docker/compose.yaml run --rm yarpgen \
  build/yarpgen --seed 42 --language c --output generated/seed-42-c
docker compose -f docker/compose.yaml run --rm yarpgen \
  build/yarpgen --seed 42 --language cpp --output generated/seed-42-cpp
```

The generator currently supports integer scalars, conditionals, arrays,
structs, input bitfields, and read-only valid pointers. C++ arrays can be
emitted as C arrays, `std::array`, `std::vector`, or `std::valarray`; accesses
use statically validated elements. Generation policies provide operator
contexts, all-/half-constant subtrees, special/reused constants,
common-subexpression reuse, and per-test shuffling of type, expression,
statement, constant, assignment-destination, and array-representation
distributions. Manifest statistics record the shuffled parameters.

Each output directory contains a test-function translation unit, an initialized
checksum driver, `test.h`, and `manifest.json`. The manifest records the seed,
configuration, expected checksum, global values, and generation statistics.
The expected checksum is an additional generator oracle; differential testing
does not require embedding it in the generated program.

Useful controls include `--functions`, `--statements`, `--expr-depth`,
`--max-nesting`, `--globals`, and `--no-policies`. Run `build/yarpgen --help`
for defaults and accepted ranges.

To compile a generated C test manually inside the container:

```sh
gcc -std=c11 -O2 -fno-lto -c generated/seed-42-c/func.c -o /tmp/func.o
gcc -std=c11 -O2 -fno-lto -c generated/seed-42-c/driver.c -o /tmp/driver.o
gcc /tmp/func.o /tmp/driver.o -o /tmp/generated-test
/tmp/generated-test
```

For C++, use `g++`, `-std=c++17`, and the `.cpp` files. Keep initialization and
test functions in separate translation units and disable LTO for the standard
configuration.

## Run a differential campaign

The campaign harness uses one to eight workers, runs each generated program
with ASan/UBSan, and compares GCC and Clang at `-O0`, `-O2`, `-O3`, and
`-O3 -mcpu=native`. Successful case directories are removed unless
`--keep-all` is supplied. Failures retain sources, logs, and reproduction
metadata.

```sh
docker compose -f docker/compose.yaml run --rm yarpgen \
  python3 scripts/campaign.py --generator build/yarpgen \
  --output artifacts/trial --tests 100 --workers 8
```

Use `--language c` or `--language cpp` to restrict languages,
`--start-seed` to select the range, and `--no-policies` for a controlled
policies-disabled comparison. `summary.json` contains status counts, aggregate
generation metrics, and candidate clusters grouped by ICE or mismatch
signature; `results.jsonl` records each case. The output
path must be new so an earlier campaign cannot be overwritten accidentally.

## Evaluate generation policies

The evaluator compares identical seeds with policies on and off, validates all
compiled checksums, summarizes generated-feature diversity, and collects GCC
`-fopt-info` and Clang YAML optimization records:

```sh
docker compose -f docker/compose.yaml run --rm yarpgen \
  python3 scripts/evaluate.py --generator build/yarpgen \
  --output artifacts/policy-evaluation --seeds 16 --repetitions 3 \
  --workers 8 --language c
```

It writes `summary.json`, per-case `results.jsonl`, `environment.txt`, and a
Markdown report. Ubuntu Clang has statistics disabled, so these emitted
optimization records are explicitly **not** presented as the paper's direct
LLVM optimization counters. Compiler source coverage is also outside the
packaged-compiler-only scope.

## Reduce a preserved failure

For an ICE or wrong-code candidate, enter its case directory inside the
container and run:

```sh
./reproduce.sh
./reduce.sh
```

`reduce.sh` uses Ubuntu's C-Reduce with four workers. Every candidate must pass
compiler-warning screening and an ASan/UBSan compile/link/run gate, and must
preserve the exact ICE or target/reference checksum signature. GCC
uninitialized warnings are screened, and every otherwise-interesting candidate
must also pass Valgrind at `-O0` so optimization cannot hide uninitialized
reads. The original function is saved as `func.original.c` or
`func.original.cpp` before reduction.
Generator mismatches and sanitizer failures are deliberately not offered as
compiler-bug reductions.

## Sanitizer build of the generator

```sh
docker compose -f docker/compose.yaml run --rm -e CC=clang -e CXX=clang++ \
  yarpgen cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DYARPGEN_ENABLE_SANITIZERS=ON
docker compose -f docker/compose.yaml run --rm yarpgen \
  cmake --build build-sanitize -j4
docker compose -f docker/compose.yaml run --rm yarpgen \
  ctest --test-dir build-sanitize -j8 --output-on-failure
```

The integration test compiles and runs generated C and C++ with GCC and Clang
at several optimization levels, checks deterministic output and checksums, and
runs generated programs with ASan/UBSan and Valgrind. The script also accepts
`--seeds N` and `--valgrind` for extended manual sweeps.

## Results and reports

- `reports/trial-campaign.md`: 1,280 generated programs and a validated GCC
  bit-field conversion finding.
- `reports/policy-evaluation.md`: matched policies-on/off validity, diversity,
  and optimization-record analysis.
- `reproducers/gcc-bitfield-conditional/`: standalone reproducer and dynamic
  safety verification.

## Current limits

- Core programs are loop-free and integer-focused; floating point, vectors, and
  loops remain deferred experimental features.
- Array elements are statically validated, bitfields are input-only, and
  generated pointers are read-only pointers to live input objects.
- Distro compiler packages are not represented as top-of-trunk builds.
- Direct LLVM statistics and instrumented compiler source coverage are not
  available under the no-compiler-build policy; optimization records are a
  separate, incomplete metric.

## Source layout

- `src/`: generator and command-line executable.
- `tests/`: unit and integration tests.
- `scripts/`: container, testing, reduction, and experiment automation.
- `docker/`: reproducible ARM64 development environment.
- `.opencode/skills/yarpgen-maintenance/`: maintenance and experiment workflow.
- `AGENTS.md`: design invariants and binding project rules.

Large generated campaigns and build products are intentionally ignored by Git.
