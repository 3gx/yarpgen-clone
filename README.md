# Clean-room YARPGen reimplementation

This repository reimplements the core ideas in the supplied OOPSLA 2020
YARPGen paper without consulting the original implementation. The focus is
UB-free C/C++ test generation, generation diversity, differential compiler
testing, and safe reduction on Linux/AArch64.

Read `AGENTS.md` for binding development, dependency, safety, and resource
rules. The implementation is currently at an early stage; this document lists
commands as they become functional.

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
contexts, special/reused constants, common-subexpression reuse, and per-test
type-distribution shuffling.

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
runs generated programs with ASan/UBSan.

## Source layout

- `src/`: generator and command-line executable.
- `tests/`: unit and integration tests.
- `scripts/`: container, testing, reduction, and experiment automation.
- `docker/`: reproducible ARM64 development environment.
- `.opencode/skills/yarpgen-maintenance/`: maintenance and experiment workflow.
- `AGENTS.md`: design invariants and binding project rules.

Large generated campaigns and build products are intentionally ignored by Git.
