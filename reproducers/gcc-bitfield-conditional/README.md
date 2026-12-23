# GCC bit-field conditional conversion reproducer

Found as C++ seed 490 during the bounded YARPGen trial campaign and reduced
with UB-gated C-Reduce.

C++17 `[expr.cond]p7` applies the usual arithmetic conversions to the second and
third operands. `[conv.prom]p5` says that an integral bit-field promotes to
`int` when `int` represents every value of the bit-field. The five-bit field in
`main.cpp` therefore promotes to `int`, making `-4` signed and the comparison
`4 >= -4` true.

Observed with Ubuntu 24.04's GCC 13.3.0 and Clang 18.1.3 on AArch64:

```text
GCC:   signed=0 size=8 comparison=0
Clang: signed=1 size=4 comparison=1
ASan/UBSan and Valgrind checks passed
```

GCC chooses `unsigned long` (eight bytes, unsigned), while Clang chooses `int`
(four bytes, signed). The C++17 promotion rule supports Clang's result.

Run `reproduce.sh` inside the development container. It compiles with both
compilers, runs the program, and checks it with ASan/UBSan and Valgrind. No
external bug report has been submitted.
