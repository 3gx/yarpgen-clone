---
name: yarpgen-maintenance
description: Maintain, test, debug, and run experiments for this clean-room YARPGen reimplementation. Use whenever work involves generated C/C++, UB avoidance, generation policies, compiler differential testing, reduction, Docker workflows, campaign metrics, or this repository's generator, even if the user only mentions a failing seed or compiler result.
---

# YARPGen maintenance and experimentation

Read `AGENTS.md` before changing the project. It contains the binding resource,
clean-room, dependency, safety, and reporting rules. Read `README.md` for the
current commands; do not assume planned features already exist.

## Development workflow

1. Establish whether the task concerns the generator, generated-program safety,
   generation diversity, the differential harness, reduction, or reporting.
2. Reproduce problems inside the ARM64 container with the exact seed and
   configuration. Keep builds at four jobs and campaign workers at eight or
   fewer.
3. For a generated-program failure, check generator correctness and UB before
   attributing anything to a compiler.
4. Add a focused regression test with the fix. Keep commits small and update
   documentation when behavior or workflows change.
5. Run the relevant unit tests, then integration and sanitizer tests. Record
   any unrun checks and the reason.

## Safety review checklist

When changing expressions or statements, trace both emission and concrete
interpretation. Check integer promotions and usual arithmetic conversions,
short-circuit and ternary evaluation, overflow, division/remainder, shifts,
casts, array bounds, object lifetimes, initialization, and checksum arithmetic.
Never demonstrate safety by executing an unsafe operation in the generator.

When changing reduction, ensure every accepted candidate preserves the original
failure and remains UB-free under the configured checks.

## Experiment workflow

- Capture `scripts/tool-versions.sh` output, command lines, seed ranges,
  policies, worker count, limits, and timestamps.
- Separate generator failures, infrastructure failures, compiler crashes, and
  checksum differences.
- Compare policies on and off using identical seed sets and resource budgets.
- Preserve small reproducers and summarize large artifacts rather than
  committing campaign output.
- Report zero-findings runs honestly and never imply packaged compilers are
  top-of-trunk or compiler source coverage was measured.

If a required capability is unavailable from distro packages, follow the
escalation procedure in `AGENTS.md` rather than building or fetching a
replacement without approval.
