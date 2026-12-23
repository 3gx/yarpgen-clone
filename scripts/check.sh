#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=${BUILD_DIR:-build}
compose=(docker compose -f "$root/docker/compose.yaml")

"${compose[@]}" build
"${compose[@]}" run --rm yarpgen \
    cmake -S . -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-Debug}"
"${compose[@]}" run --rm yarpgen cmake --build "$build_dir" -j4
"${compose[@]}" run --rm yarpgen ctest --test-dir "$build_dir" -j8 --output-on-failure
