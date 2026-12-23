# yarpgen-compare

Conversation Name:
yarpgen-compare

Conversation ID:
ses_d5cbf9ff0ffeB8lMfvbzvVjNFI

Slug:
silent-otter

Project:
/Users/egx/soft/yarpgen.git

Started:
2026-12-23T14:13:54.864Z

Updated:
2026-12-23T17:37:57.585Z

Turns:
5

Kind:
root

---

# Table of Contents

- [Turn 5 — okay now read ../yarpgen-fable.git and this repo (main branch), and ../yarpgen-gold.git and compare the imeplmetnation a…](#turn-5)
- [Turn 4 — yes all commits .from yargeg-faneble.git to this repo/fable branch rpeort](#turn-4)
- [Turn 3 — okay i need to nuke commita in yarpget.git fable branch there is one commit, and replace it with commit from ../yarpgen-…](#turn-3)
- [Turn 2 — Loops, floating point and vectors (the paper's experimental features) are not implemented. are thes eimplemented?](#turn-2)
- [Turn 1 — do it from the top again read this repo and ../yarpgen-gold.git as a reference, tell me how thi simplemetnation matches …](#turn-1)

---

[opencode-transcript-state]: <urn:opencode-transcript:state:eyJ2IjogMSwgImxlbmd0aHMiOiBbNDg1LCAxNjEzLCAyNDg5LCAxMzkxLCA0NjU4XX0>
[opencode-transcript-body]: <urn:opencode-transcript:body>

## Turn 1

> do it from the top again
> 
> read this repo and ../yarpgen-gold.git as a reference, tell me how thi simplemetnation matches the paper and the reference, give a score  and jsutify it.

[Back to TOC](#table-of-contents)

The first verification batch passed (300/300 fresh-seed programs clean across sanitizers and all eight compiler configurations). The larger-program stress batch is still running; I'll deliver the full comparison and score as soon as it finishes.

---

## Turn 2

> Loops, floating point and vectors (the paper's experimental features) are not implemented.
> 
> are thes eimplemented?

[Back to TOC](#table-of-contents)

No — none of the three is implemented in this repo, and the paper's own reference generator doesn't have them either.

| | Loops | Floating point | Vectors |
|---|---|---|---|
| This repo | No | No | No |
| Reference `origin/v1` (the 2020 paper's generator) | No | No | No |
| Reference `origin/experimental_loop` (2018) | Yes | No | Unclear |
| Reference `main` (the 2023 loop generator) | Yes | Stub only | No |

- **This repo:** statements are declaration, assignment and `if` only, and every type is an integer type. This is deliberate: `AGENTS.md` and the README list all three as deferred.
- **Reference v1:** its statement classes are declaration, expression, `if` and scope, and its types are integer, struct, array and pointer. The paper says these features lived in "experimental versions" and were not used in its evaluation, which matches.
- **Reference `experimental_loop`:** it has loop statement classes. It also has classes named `Vector`, but I only checked class names, and they look like array/range helpers rather than OpenCL vector types.
- **Reference `main`:** loops are the whole point of it (sequences, nests, stencils, reductions). `FPType` is an empty class marked "stub for now". The "vector" code there is about making loops vectorizable (pragmas, loop shapes), not vector data types.

I did not deduct points for this in the 62/100, since the paper's main generator and evaluation exclude these features too.

---

## Turn 3

> okay i need to nuke commita in yarpget.git fable branch there is one commit, and replace it with commit from ../yarpgen-fable.git, explroe and report if you cand o this

[Back to TOC](#table-of-contents)

Yes, I can do this, and it's low-risk. I only explored; nothing has been changed yet.

## What I found

- **`fable` in `yarpgen.git`:**
  - It has one commit, `2730401`, and is the branch currently checked out.
  - It was never pushed: `origin` only has `main` and `kimi-3-1-pro`, so no force-push is involved.
  - The commit is not unique to `fable`: it is also the root commit of `main` and `kimi-3-1-pro`. "Nuking" it only repoints `fable`; the commit itself survives on those branches.
- **`../yarpgen-fable.git`:**
  - It has one branch, `main`, with 16 linear commits ending at `28da734`.
  - The working tree is clean, it has no remotes, and the whole repo is 880 KB.
- **The histories are unrelated.** The two root commits differ (`AGENTS.md` is substantially different and the fable repo adds a `.gitignore`), so after the swap `fable` will share no ancestor with `main`.
- **Working tree here:** the only uncommitted items are untracked leftovers from `main` (`artifacts/`, `build/`, `build-sanitize/`, `scripts/__pycache__`). None collide with files in the fable repo, so they would be left in place.

## How I'd do it

```sh
git fetch ../yarpgen-fable.git main
git reset --hard FETCH_HEAD      # while on fable
```

This brings over all 16 commits with their original hashes, authors and dates. It is undoable: the old tip stays in the reflog and on `main`.

## Things to know before I run it

- **Unrelated history:** GitHub will not be able to diff or open a PR between `fable` and `main`. If you want them comparable, I can instead re-parent the 16 commits onto `2730401`; this keeps every tree and message but changes the hashes.
- **Stale build directories:** `build/` and `build-sanitize/` belong to the other implementation. The fable repo's `.gitignore` covers both, but they would be stale for its CMake setup. `artifacts/` and `scripts/` would stay as untracked clutter. I'd leave all of these alone unless you want them removed.
- **Pushing:** I won't push unless you ask.

## One decision for you

You said "commit" (singular), but the fable repo has 16. Do you want:

1. **All 16 commits as they are** — my recommendation and what the commands above do.
2. **One squashed commit** containing the final tree.

Tell me which and I'll run it.

---

## Turn 4

> yes all commits .from yargeg-faneble.git to this repo/fable branch rpeort

[Back to TOC](#table-of-contents)

Done: `fable` in this repo now holds all 16 commits from `../yarpgen-fable.git`, with identical hashes.

- **Result:** `fable` points at `28da734` ("addcomparison"), the same tip as the source repo's `main`. The commit list and the final tree match the source exactly, and the repository integrity check is clean.
- **Old commit:** `2730401` is gone from `fable` but still exists as the root of `main` and `kimi-3-1-pro`, which are untouched.
- **Not pushed:** `fable` exists only locally, and I left `../yarpgen-fable.git` as it was.

Three things to be aware of:

- **Unrelated history:** `fable` shares no ancestor with `main`, so GitHub won't be able to diff or open a PR between them.
- **Stale build directories:** `build/` and `build-sanitize/` are still on disk from the `main` implementation, now hidden by this branch's `.gitignore`. `build/yarpgen` is the other implementation's binary, and this branch's harness runs `build/yarpgen`, so rebuild or delete them before running anything here. `artifacts/` also remains as an untracked leftover.
- **Clean-room rule:** this branch's `AGENTS.md` forbids reading `../yarpgen-gold.git` and `../yarpgen.git`. This session read both for the earlier review, so don't use it for implementation work on `fable`.

---

## Turn 5

> okay now read ../yarpgen-fable.git and this repo (main branch), and ../yarpgen-gold.git and compare the imeplmetnation and score them on different metrics, go

[Back to TOC](#table-of-contents)

## Weighted comparison: gold 9.1 / fable 7.9 / main 6.9 (out of 10)

I read all three implementations and reports, and I personally ran fable's rewrite test and a 24-test campaign in its container. I did not run gold, since that would require building the reference from source.

My weights and scores (0–10):

| Metric | Weight | gold v1 | fable | main | Why |
|---|---:|---:|---:|---:|---|
| UB freedom and value semantics | 20 | 9.5 | 9.5 | 8.0 | Gold and fable check all rewrites at small widths against independent references (gold at 4 bits plus a Z3 proof, fable at 3–7 bits, 932,976 cases, 0 failures). Main's exhaustive test promotes to `int` and never reaches overflow. All three were clean in their campaigns. |
| Generator breadth | 15 | 10 | 7.0 | 5.5 | Gold has nested structs, arrays of structs, static members, pointers in all categories (including local pointers), const inputs and configurable C/C++ standards. Fable adds const inputs, static members and pointer access, but only flat aggregates. Main lacks const inputs and nested aggregates and has a fixed layout of about 67 statements per test. |
| Policies and diversity | 15 | 9.5 | 7.5 | 6.5 | Gold shuffles 23 distributions. Fable shuffles nearly every weight, has node- and region-level contexts and a working CSE buffer; its measured operator entropy is 3.0 bits per test with policies versus 4.25 without, with 12× more spread across tests. Main shuffles ~12 distributions, but its CSE reuses only about 0.7 times per test. |
| Harness and triage | 10 | 9.5 | 8.5 | 7.0 | Fable reads JSON matrices, enforces memory and time limits, resumes, retries, separates `generator_bug` from compiler bugs, and records CPU/RSS. Main has a hard-coded matrix and coarse bucketing. Gold's matrix is configurable and it has process management. |
| Safe reduction and classification | 8 | 7.0 | 8.5 | 7.5 | Fable's interestingness test adds a unity build, both-compiler warning errors, both sanitizers and MSan or Valgrind, and it checks a checksum difference rather than an exact pair, so it shrinks well. Fable's classifier uses Clang opt-bisect with binary search and a GCC flag sweep, proven on seeded faults. Main's Valgrind gate is good but exact-checksum matching stalls reduction. Gold's guards are weaker (UBSan and one warning). |
| Evaluation by the paper's method | 10 | 9.5 | 8.0 | 5.0 | Gold is the paper's own evaluation. Fable uses real GCC statistics and a Clang pass-change proxy, with 30 repetitions and a Welch test; it reports 1.90 for GCC and 1.57 for Clang per equal time, but only 0.85 and 0.75 per test, and says so. Main used sparse remarks with no counters or coverage. |
| Container and reproducibility | 7 | 6.0 | 8.0 | 8.5 | Main's Ubuntu 24.04 image with GCC 13.3 and Clang 18.1 is rebuildable but old. Fable has trunk snapshots (GCC 17, Clang 24) but an unpinned Debian unstable and apt.llvm.org base, so it changes when rebuilt. Gold has no pinned container and needs a from-source compiler build. |
| Bug-hunting results | 7 | 10 | 6.0 | 7.0 | Gold reported over 220 bugs. Fable found none in 17,068 tests and reports that honestly. Main's one finding (GCC's bit-field conditional conversion) is real, though it matches known GCC reports (PR 122811, 128971). |
| Code quality, tests, docs | 8 | 8.5 | 7.0 | 8.0 | Gold is the reference implementation but has no unit tests. Fable's generator is one 1,062-line file with batched commits, though with strong docs and skill. Main has modular files, 8 CTest targets and evenly spaced commits. |

## My verification of fable

- The rewrite test passes: 932,976 cases, 0 failures.
- The generator built cleanly in the container and produced a 19 KB C test.
- A fresh 24-test campaign in the fable container (8 workers, separate seeds, its full matrix, policies mixed) came back all `ok` with 0 generator bugs.

## Caveats

- `../yarpgen-fable.git/reports/fable-compare-three.md` contains a prior comparison scored by the fable model itself. I read it only as data and did not use its numbers.
- The work conditions were not equal. Main's instructions barred trunk compilers and any outside packages, while fable's allowed `apt.llvm.org` and Debian unstable packages. That materially affects the toolchain and evaluation scores.
- Fable already read both other implementations before this comparison, so its clean-room status is the same as this session's: don't reuse it for further implementation work.

---

