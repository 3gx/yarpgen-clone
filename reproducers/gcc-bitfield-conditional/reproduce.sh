#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build=${TMPDIR:-/tmp}/yarpgen-gcc-bitfield-conditional
mkdir -p "$build"

g++ -std=c++17 -O0 "$root/main.cpp" -o "$build/gcc"
clang++ -std=c++17 -O0 "$root/main.cpp" -o "$build/clang"
printf 'GCC:   '
"$build/gcc"
printf 'Clang: '
"$build/clang"

clang++ -std=c++17 -O1 -g -fsanitize=address,undefined \
    -fno-sanitize-recover=all "$root/main.cpp" -o "$build/sanitized"
"$build/sanitized" >/dev/null
clang++ -std=c++17 -O0 -g "$root/main.cpp" -o "$build/valgrind"
valgrind --error-exitcode=99 --leak-check=full \
    --errors-for-leak-kinds=definite --track-origins=yes \
    "$build/valgrind" >/dev/null
printf 'ASan/UBSan and Valgrind checks passed\n'
