#!/bin/sh
# Run a command inside the experiment container, with the repository mounted
# at /work. At most 8 CPUs (AGENTS.md, rule 5).
#   docker/run.sh <command> [args...]
set -e
IMAGE="${YARPGEN_IMAGE:-yarpgen-fable:2026-12-23}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
exec docker run --rm --cpus="${YARPGEN_CPUS:-8}" -v "$ROOT":/work -w /work "$IMAGE" "$@"
