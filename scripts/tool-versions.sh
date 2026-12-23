#!/usr/bin/env bash
set -euo pipefail

printf 'Architecture: '
uname -m
printf 'Distribution: '
. /etc/os-release
printf '%s %s\n' "$ID" "$VERSION_ID"

for tool in gcc g++ clang clang++ clang-format cmake ninja python3 llvm-cov creduce valgrind; do
    if command -v "$tool" >/dev/null 2>&1; then
        printf '\n== %s ==\n' "$tool"
        "$tool" --version 2>&1 | sed -n '1,3p'
    else
        printf '\n== %s: not installed ==\n' "$tool"
    fi
done

printf '\n== Package versions ==\n'
dpkg-query -W -f='${binary:Package}\t${Version}\n' \
    build-essential clang clang-format cmake creduce gcc g++ gcovr libclang-rt-dev llvm \
    ninja-build python3 valgrind
