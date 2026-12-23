---
name: yarpgen
description: Operate and extend this YARPGen reimplementation - build it, run or extend a compiler-testing campaign, triage and reduce a failure, measure diversity with optimization counters, or add a generator feature. Use for any task in this repository that runs experiments or changes the generator or harness.
---

# Working with this YARPGen reimplementation

Read `AGENTS.md` first. Its hard rules apply to everything below: arm64 only,
packaged compilers only, at most 8 threads, experiments only in the container,
no test code sent to external services, no upstream bug filing.

All commands run from the repository root on the host. They start the
container themselves.

## Build and self-test

```
make image      # once, or to refresh the compilers (see "Refreshing compilers")
make build
make test       # exhaustive rewrite-rule check, then an 80-test differential run
```

`make test` must report only `ok` outcomes. Anything else is a generator bug
until proven otherwise.

## Run or extend a campaign

```
make campaign MINUTES=60 JOBS=8 OUT=out/campaign
make summary OUT=out/campaign
```

For C++ tests add `CONFIG=configs/cxx.json OUT=out/campaign-cxx`.

Two rules before starting anything: add up the threads of everything already
running (8 in total, `JOBS` sets a container's share), and never run a target
that rebuilds (`build`, `test`, `campaign`, `counters`, `coverage`, `seeded`)
while a campaign is running, because the campaign is using `build/yarpgen`.
To extend a running setup, call `docker/run.sh python3 harness/campaign.py run
...` directly. To try a changed generator, build it into another directory
and point `YARPGEN_BIN` at it.

Running the same command again extends the campaign: seeds continue after the
highest one recorded and results are added to the same directory. Results are
`out/<name>/results-w*.jsonl` (one line per test) and `summary.json`.

Before a long run, look at `peak_child_rss_mb` in a short run's summary. The
container has 8 GB: if `JOBS x peak` approaches that, lower `JOBS`.

The compiler matrix is `configs/default.json`. `reference` builds and the
generator's prediction define correct behaviour; `sanitizer` builds check the
test itself; every other entry is under test.

## Triage a failure

Failures are kept in `out/<name>/failures/<outcome>/<seed>/` with the test
files and `failure.txt` (status per configuration and compiler output).

| Outcome | First question |
|---|---|
| `generator_bug` | Which is wrong, the prediction or the code? Reproduce with `build/yarpgen --seed N -o dir`. Fix before anything else: this is a false positive. |
| `sanitizer_disagreement` | One sanitizer fired, the other did not. Read the report: either a generator bug or a bug in that compiler's sanitizer. |
| `ice` | Is the message already in the compiler's bug tracker? Search for the error text only. |
| `wrong_code` | Which configuration disagrees? Reduce it (below), then read the reduced test by hand and confirm it is well defined. |
| `resource` | Timeout or out of memory. Not a compiler bug report. |

A test is reproducible from its seed and the generator version alone.

## Reduce a failure

First get a fingerprint, so tests that hit the same bug land in one bucket:

```
docker/run.sh python3 harness/classify.py --dir out/campaign/failures/wrong_code/SEED --bad "clang-24 -O3"
```

Then reduce one test per bucket (add `--lang c++` to both tools for C++ tests):

```
docker/run.sh python3 harness/reduce.py --dir out/campaign/failures/wrong_code/SEED \
    --kind wrong_code --bad "clang-24 -O3" --jobs 4
docker/run.sh python3 harness/reduce.py --dir out/campaign/failures/ice/SEED \
    --kind ice --bad "gcc-17 -O3"
```

The result is in `SEED/reduce/`: the three reduced files, `interesting.sh`,
and `REPRO.md`. The interestingness test rejects any candidate that is not a
valid, UB-free program before it looks at the bug: strict warnings with both
compilers, UBSan and ASan with both compilers, MSan (or valgrind), agreement
of all reference builds, and consistent declarations across files. Never
weaken these guards to make a reduction "work": a reduced wrong-code test with
undefined behaviour is worthless.

Do not file the result upstream. Write it up for the owner.

## Prove the pipeline without a real compiler bug

```
make seeded
```

`harness/faulty_cc.py` is a deliberately broken compiler: `--fault wrong`
compiles `%` as `/`, `--fault ice` "crashes" on a line with both `<<` and `%`.
The seeded campaign must find both, and `reduce.py` must shrink them to a few
lines that still contain the trigger.

## Measure the effect of generation policies

```
make counters JOBS=8
```

This follows paper section 4.3: repetitions of a fixed time slice with and
without policies, a 95% test per counter, and the geometric mean of ratios.
GCC counters come from `-fdump-statistics`. The packaged Clang has statistics
compiled out, so its proxy is how often each pass changed the code. Reports
are `out/counters/<compiler>-report.json`.

## Coverage and the metrics report

```
make coverage JOBS=3
make report
```

`coverage` runs compilations under valgrind's callgrind. For Clang it reports
executed functions and lines of libLLVM by area. For GCC it can only report
the share of `cc1`'s machine instructions, because Debian packages no debug
symbols for `cc1`. `report` rebuilds `reports/metrics.md` from everything in
`out/`. `reports/results.md` is written by hand around those numbers.

## Change the generator

- Semantics live in `src/ir.h`; generation, policies and emission in
  `src/yarpgen.cpp`.
- A new operator or type needs four things together: its evaluation, its UB
  predicate, its rewrite, and a case in `tests/test_rewrites.cpp`.
- The generator's evaluator is the source of truth for the predicted
  checksum. If it disagrees with both `-O0` builds, the evaluator is wrong.
- After any change: `make test`, then a campaign of a few thousand tests with
  zero `generator_bug` outcomes before trusting it.
- Keep output deterministic per seed: no standard-library distributions, no
  floating-point library calls in choices.

## Refreshing compilers

```
make refresh
make test IMAGE=yarpgen-fable:YYYY-MM-DD
```

`make refresh` builds a new image from scratch under today's date, so the old
image stays available. apt.llvm.org does not keep old nightlies: keep the old
image for as long as its results must stay reproducible. Pass the new tag as
`IMAGE=...` to every target. `harness/report.py` records the compiler
versions in every metrics report.
