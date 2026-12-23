# Generation-policy evaluation

## Method

The evaluation compared identical seeds with generation policies enabled and
disabled, using the finished generator and Ubuntu 24.04's packaged GCC 13.3.0
and Clang 18.1.3 on Linux/AArch64.

Each language experiment used three repetitions of 16 seeds (0 through 47), 48
programs per policy, two functions, 16 top-level statements per function,
expression depth four, 12 global objects, and eight workers. Every program was
compiled and run with GCC and Clang at `-O2` and `-O3`, with LTO disabled.
Optimization records were collected from GCC `-fopt-info-optimized-all` and
Clang's YAML optimization-record output.

The raw artifacts are `artifacts/policy-evaluation-c-final/` and
`artifacts/policy-evaluation-cpp-final/`. Each contains the full environment,
per-case results, aggregate JSON, and a generated Markdown summary.

## Validity and structural diversity

Every generated source and every expected checksum was unique within each
48-program group. All compiler configurations produced the generator's expected
checksum.

| Language | Policies | Cases | Valid | Invalid | Unique sources | Expressions | Source bytes |
|---|---|---:|---:|---:|---:|---:|---:|
| C | on | 48 | 48 | 0 | 48 | 27,880 | 464,596 |
| C | off | 48 | 48 | 0 | 48 | 27,874 | 458,538 |
| C++ | on | 48 | 48 | 0 | 48 | 28,147 | 471,338 |
| C++ | off | 48 | 48 | 0 | 48 | 27,427 | 450,825 |

Both language runs emitted all 17 supported binary operators and all four
supported unary operators. Policies deliberately changed the composition of
the programs:

| Language | Metric | On | Off |
|---|---|---:|---:|
| C | All-constant subtree selections | 309 | 0 |
| C | Half-constant subtree selections | 602 | 0 |
| C | Common-subexpression reuse | 55 | 0 |
| C | Addition nodes | 812 | 407 |
| C | Left-shift nodes | 241 | 430 |
| C++ | All-constant subtree selections | 287 | 0 |
| C++ | Half-constant subtree selections | 624 | 0 |
| C++ | Common-subexpression reuse | 65 | 0 |
| C++ | Addition nodes | 843 | 414 |
| C++ | Left-shift nodes | 252 | 423 |

This confirms that the policies are active and skew programs rather than merely
relabeling the same distribution. Similar expression counts with different
operator mixes and 100% unique sources are useful diversity evidence, but they
do not prove optimizer coverage by themselves.

## Optimization-record totals

The ratios below compare emitted optimization records, not complete compiler
transformation counts.

| Language | Configuration | On | Off | On/off ratio |
|---|---|---:|---:|---:|
| C | Clang `-O2` | 76 | 105 | 0.7238 |
| C | Clang `-O3` | 76 | 105 | 0.7238 |
| C | GCC `-O2` | 9 | 7 | 1.2857 |
| C | GCC `-O3` | 9 | 7 | 1.2857 |
| C++ | Clang `-O2` | 1,342 | 1,711 | 0.7843 |
| C++ | Clang `-O3` | 1,342 | 1,711 | 0.7843 |
| C++ | GCC `-O2` | 1,122 | 1,337 | 0.8392 |
| C++ | GCC `-O3` | 995 | 1,245 | 0.7992 |

The C GCC increase is based on very few records and should not be
overinterpreted. The C++ aggregate is dominated by inline remarks.

### Clang pass breakdown

| Language | Pass | On | Off |
|---|---|---:|---:|
| C | GVN | 68 | 100 |
| C | SLP vectorizer | 8 | 5 |
| C++ | GVN | 96 | 112 |
| C++ | Inline | 1,234 | 1,595 |
| C++ | SLP vectorizer | 12 | 4 |

The geometric mean of per-pass on/off ratios over shared nonzero passes was
**1.0431 for C** (two passes) and **1.2577 for C++** (three passes). This shows
improvement in parts of the optimizer despite lower aggregate remark totals.
It is not evidence of a uniform improvement across all scalar optimizations.

Paired, pseudocount-smoothed exploratory geometric means were:

| Language | Metric | GCC `-O2` | GCC `-O3` | Clang `-O2`/`-O3` |
|---|---|---:|---:|---:|
| C | Paired geometric mean | 1.0341 | 1.0341 | 0.6973 |
| C++ | Paired geometric mean | 1.0126 | 0.9980 | 0.6910 |

The paired intervals and small pass counts make these exploratory results, not
a reproduction of the paper's statistical confidence analysis.

## Conclusion

Generation policies produce measurable structural diversity and increased
records in selected areas, including SLP vectorization and the per-pass
geometric mean. Aggregate optimization remarks decreased in three of the four
broad language/compiler comparisons, with sparse C GCC records being the
exception. The correct conclusion is **mixed optimization impact**, not the
paper's reported average 20%/40% counter improvement.

The primary correctness result is stronger for this corpus: all 192 A/B
programs were valid, deterministic, and checksum-consistent in every measured
configuration.

## Limitations

- Ubuntu Clang reports that LLVM statistics are disabled. Direct LLVM
  optimization counters were therefore unavailable and were not built or
  fabricated.
- GCC `-fopt-info` and Clang optimization records contain emitted remarks, not
  every transformation. InstCombine and other passes without suitable remarks
  cannot be evaluated through this data.
- Instrumented compiler source coverage was not measured because building
  GCC/LLVM is outside the authorized scope.
- These are small, bounded experiments on packaged compilers, not top-of-trunk
  campaigns or direct reproductions of the paper's multi-day experiments.

## Reproduction

```sh
python3 scripts/evaluate.py --generator build/yarpgen \
  --output artifacts/policy-evaluation-c-final \
  --seeds 16 --repetitions 3 --workers 8 --language c

python3 scripts/evaluate.py --generator build/yarpgen \
  --output artifacts/policy-evaluation-cpp-final \
  --seeds 16 --repetitions 3 --workers 8 --language cpp
```

Run these commands inside the ARM64 development container. Output directories
must be new.
