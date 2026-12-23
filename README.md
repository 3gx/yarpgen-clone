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

## Source layout

- `src/`: generator and command-line executable.
- `tests/`: unit and integration tests.
- `scripts/`: container, testing, reduction, and experiment automation.
- `docker/`: reproducible ARM64 development environment.
- `.opencode/skills/yarpgen-maintenance/`: maintenance and experiment workflow.
- `AGENTS.md`: design invariants and binding project rules.

Large generated campaigns and build products are intentionally ignored by Git.
