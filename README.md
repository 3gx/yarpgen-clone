# YARPGen, reimplemented

A random generator of C programs for finding compiler bugs by differential
testing, reimplemented from scratch from the paper *Random Testing for C and
C++ Compilers with YARPGen* (OOPSLA 2020, `yarpgen-ooplsa-2020.pdf`).

Every generated program is free of undefined behaviour by construction and
prints a checksum that the generator predicts in advance. If a compiler
crashes on it, or an optimized build prints a different checksum, the compiler
has a bug.

- Design, rules and paper notes: [`AGENTS.md`](AGENTS.md)
- Procedures (campaigns, triage, reduction): [`.claude/skills/yarpgen/SKILL.md`](.claude/skills/yarpgen/SKILL.md)
- Results so far: [`reports/`](reports/)

## Quick start

Needs Docker on an arm64 host. Everything runs in a container built from
packaged compilers: a GCC trunk snapshot (`gcc-17`) and the LLVM nightly
(`clang-24`).

```
make image                      # build the container (a few minutes)
make build                      # build the generator
make test                       # rule check + 80-test differential self-test
make campaign MINUTES=60 JOBS=8 # hunt for bugs; run again to extend
make summary
make campaign CONFIG=configs/cxx.json OUT=out/campaign-cxx   # the same for C++ tests
make counters coverage report   # diversity and coverage metrics, then reports/metrics.md
make seeded                     # prove the pipeline on a deliberately broken compiler
```

Use at most 8 threads in total across everything that is running, and never
rebuild while a campaign is running (see `AGENTS.md`).

One test by hand:

```
docker/run.sh sh -c 'mkdir -p /tmp/t && build/yarpgen --seed 42 -o /tmp/t && ls /tmp/t'
```

| File | Content |
|---|---|
| `func.c` | the test functions: the code under test |
| `driver.c` | globals, `main`, checksum |
| `init.h` | shared declarations |
| `expected.txt` | the checksum the generator predicts |
| `meta.json` | shuffled parameters and counts, for diversity metrics |

Generator options: `--seed N`, `-o DIR`, `--std c|c++`, `--no-policies`,
`--stmts N`. With `--std c++` the files are `func.cpp` and `driver.cpp`.

## What is where

| Path | Purpose |
|---|---|
| `src/ir.h` | integer semantics, UB detection, rewrite rules |
| `src/yarpgen.cpp` | generation, policies, emission |
| `tests/test_rewrites.cpp` | exhaustive check of the rewrite rules |
| `harness/campaign.py` | generate, compile, run, compare, classify |
| `harness/reduce.py` | C-Vise reduction with UB guards |
| `harness/classify.py` | bucket a failure by crash message or hiding pass |
| `harness/counters.py` | optimization counters with and without policies |
| `harness/coverage.py` | coverage approximation of the packaged compilers |
| `harness/report.py` | metrics report from the results |
| `harness/faulty_cc.py` | deliberately broken compiler for pipeline proofs |
| `configs/` | compiler matrices |
| `docker/` | container recipe and wrapper |
