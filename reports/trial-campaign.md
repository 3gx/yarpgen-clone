# Trial compiler-testing campaign

## Scope and environment

The final trial used the completed generator with policies enabled on
Linux/AArch64 in the Ubuntu 24.04 container. The compilers were distro-packaged
GCC/G++ 13.3.0 and Clang/Clang++ 18.1.3. No GCC/LLVM source build was performed.

Two campaigns covered seeds 0 through 639, once as C and once as C++:

- `artifacts/trial-final/`: seeds 0–127, 256 cases, 44.556 seconds.
- `artifacts/trial-extended/`: seeds 128–639, 1,024 cases, 180.769 seconds.

Total wall time was 225.325 seconds with eight workers. Each case was first
compiled and run with Clang ASan/UBSan, then with both compiler families at
`-O0`, `-O2`, `-O3`, and `-O3 -mcpu=native`, all with LTO disabled. This is
11,520 compile/link/run configurations across 1,280 generated programs, or
23,040 individual source compilations before candidate rechecks.

## Outcomes

| Result | Cases |
|---|---:|
| Passed all sanitizer and differential checks | 1,279 |
| Validated GCC wrong-code finding | 1 |
| ICE candidates | 0 |
| Sanitizer failures | 0 |
| Generator errors or generator checksum mismatches | 0 |
| Nondeterministic/infrastructure failures | 0 |

No finding is claimed for the empty ICE, generator-error, sanitizer-failure, or
infrastructure categories. The one wrong-code candidate was analyzed and
reduced; it was not reported externally.

## Structural diversity

The campaigns generated **777,029 expression nodes** and included every one of
the 17 supported binary operators and four supported unary operators.

| Metric | Count |
|---|---:|
| Scalar global objects | 7,680 |
| Array global objects | 2,560 |
| Struct global objects | 2,560 |
| Read-only pointer objects | 2,560 |
| All-constant subtree selections | 8,527 |
| Half-constant subtree selections | 17,080 |
| Constant-reuse events | 41,686 |
| Common-subexpression reuse | 1,064 |
| Declarations | 30,751 |
| Assignments | 40,441 |
| Conditional statements | 13,669 |

These counts demonstrate broad syntactic coverage and active policy
composition. They are not a substitute for compiler transformation coverage;
`policy-evaluation.md` discusses the available optimization-record evidence and
its limits.

## Validated finding: GCC bit-field conditional conversion

C++ seed 490 produced the generator/Clang checksum with Clang at every
optimization level and a different checksum with GCC at every optimization
level. The consistency at `-O0` suggested front-end semantics rather than an
optimizer defect.

UB-gated C-Reduce isolated the essential expression:

```cpp
4 >= (zero ? value.value : -4)
```

where `value.value` is a five-bit field declared as `unsigned long`.

The final standalone reproducer is
`reproducers/gcc-bitfield-conditional/main.cpp`:

```text
GCC:   signed=0 size=8 comparison=0
Clang: signed=1 size=4 comparison=1
ASan/UBSan and Valgrind checks passed
```

C++17 `[expr.cond]p7` applies the usual arithmetic conversions to the second
and third operands. `[conv.prom]p5` promotes an integral bit-field to `int`
when `int` can represent every value of the bit-field. That rule selects `int`
here, making the comparison `4 >= -4` true. Clang matches this rule; GCC chooses
`unsigned long` and evaluates the comparison as false.

This is a **standard-backed GCC front-end type-conversion/wrong-code finding**,
not an optimization-bug claim. It has not been confirmed with GCC upstream and
has not been submitted externally. Run
`reproducers/gcc-bitfield-conditional/reproduce.sh` in the container to
reproduce it and its dynamic safety checks.

## Reduction safety result

The first reduction introduced an uninitialized `long` and was therefore not a
valid reproducer. ASan/UBSan missed it, Clang did not diagnose it in this case,
and Valgrind at `-O1` was insufficient because optimization could hide it.
Manual review caught the problem.

The reducer was strengthened in commit `ce4c45e` so that:

- GCC `-Wuninitialized` and `-Wmaybe-uninitialized` diagnostics are screened on
  every candidate;
- ASan/UBSan compile/link/run checks remain mandatory;
- every otherwise-interesting candidate must pass Valgrind at `-O0`;
- the exact ICE or target/reference checksum signature must remain present.

Reduction then restarted from the original source and produced a valid case.
The committed standalone reproducer is smaller and directly exposes the type
difference. Regression tests inject both division by zero and uninitialized
reads and verify that both are rejected.

This episode is also why the initial candidate count was not treated as a
confirmed compiler-bug count without semantic analysis.

## Additional validation

- All **8/8 CTest tests pass** in the normal GCC build.
- All **8/8 CTest tests pass** in the Clang ASan/UBSan build.
- The 32-seed/two-language integration sweep completed **512 compile/run
  checks**, including ASan/UBSan and Valgrind, with deterministic and
  differentially consistent results.
- Exhaustive signed-char operation and repair tests pass under both normal and
  sanitizer builds.

Earlier development testing found and fixed generator defects involving C
file-scope pointer initializers and narrow bit-field promotion. They were not
misreported as compiler bugs.

## Limitations

- The campaign was a short bounded trial, not a multi-day or top-of-trunk
  campaign.
- Packaged compilers do not provide direct LLVM statistics, and compiler source
  coverage was outside the no-compiler-build scope.
- One finding does not establish a general bug-discovery rate or provide a
  statistically meaningful comparison with the original paper.
- Core generated programs remain loop-free and integer-focused. Floating point,
  vectors, and loops are deferred.

## Reproduction

```sh
python3 scripts/campaign.py --generator build/yarpgen \
  --output artifacts/trial-final --tests 128 --workers 8

python3 scripts/campaign.py --generator build/yarpgen \
  --output artifacts/trial-extended --start-seed 128 --tests 512 --workers 8

reproducers/gcc-bitfield-conditional/reproduce.sh
```

Run campaign commands inside the ARM64 container. Output directories must be
new.
