#!/usr/bin/env python3
"""Effect of generation policies on optimization counters (paper section 4.3).

For each compiler, runs repetitions of a fixed time slice with and without
generation policies, sums the compiler's optimization counters over the tests
of each repetition, and tests every counter at 95% confidence.

  python3 harness/counters.py run --compiler gcc --reps 30 --seconds 15 --jobs 3 --out out/counters
  python3 harness/counters.py report --compiler gcc --out out/counters

Counters:
  gcc    -fdump-statistics-stats, as in the paper.
  clang  the packaged nightly has LLVM statistics compiled out, so the proxy
         is how many times each pass changed the code (-print-changed).
Standard library only.
"""
import argparse
import glob
import json
import math
import multiprocessing
import os
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# YARPGEN_BIN selects another generator build, e.g. one under test.
GEN = os.environ.get("YARPGEN_BIN") or os.path.join(ROOT, "build", "yarpgen")

GCC_LINE = re.compile(r'^(\d+) (\S+) "(.*)" (-?\d+)$')
HISTOGRAM = re.compile(r"^(.*) == (-?\d+)$")
LLVM_LINE = re.compile(r"^\*\*\* IR Dump After (.+) on .* \*\*\*$", re.M)


def gcc_counters(d):
    subprocess.run(["gcc-17", "-O3", "-w", "-c", "func.c", "-fdump-statistics-stats"], cwd=d,
                   capture_output=True, timeout=300)
    out = {}
    for path in glob.glob(os.path.join(d, "func.c.*.statistics")):
        with open(path) as f:
            for line in f:
                m = GCC_LINE.match(line.strip())
                if not m:
                    continue
                name, count = m.group(3), int(m.group(4))
                h = HISTOGRAM.match(name)
                if h:  # histogram event "name == value": accumulate value * occurrences
                    name, count = h.group(1), int(h.group(2)) * count
                key = "%s.%s" % (m.group(2), name)
                out[key] = out.get(key, 0) + count
    return out


def clang_counters(d):
    p = subprocess.run(["clang-24", "-O3", "-w", "-c", "func.c", "-mllvm", "-print-changed=quiet"],
                       cwd=d, capture_output=True, timeout=300)
    text = p.stdout.decode(errors="replace") + p.stderr.decode(errors="replace")
    out = {}
    for name in LLVM_LINE.findall(text):
        out[name] = out.get(name, 0) + 1
    return out


def repetition(task):
    """One time slice of generate-and-compile in one mode."""
    index, mode, compiler, seconds, tmp = task
    measure = gcc_counters if compiler == "gcc" else clang_counters
    d = os.path.join(tmp, "c%d" % index)
    totals, tests = {}, 0
    seed = 10_000_000 + index * 100_000
    end = time.time() + seconds
    while time.time() < end:
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        cmd = [GEN, "--seed", str(seed), "-o", d] + (["--no-policies"] if mode == "nogp" else [])
        subprocess.run(cmd, check=True, capture_output=True)
        for k, v in measure(d).items():
            totals[k] = totals.get(k, 0) + v
        tests += 1
        seed += 1
    shutil.rmtree(d, ignore_errors=True)
    return {"mode": mode, "tests": tests, "counters": totals}


def cmd_run(opts):
    if opts.jobs > 8:
        sys.exit("at most 8 jobs (AGENTS.md, rule 5)")
    os.makedirs(opts.out, exist_ok=True)
    tmp = "/tmp/yarpgen-counters-%s" % opts.compiler
    # Alternate the two modes so both see the same machine load.
    tasks = [(2 * r + i, mode, opts.compiler, opts.seconds, tmp)
             for r in range(opts.reps) for i, mode in enumerate(("gp", "nogp"))]
    with multiprocessing.Pool(opts.jobs) as pool:
        reps = pool.map(repetition, tasks, chunksize=1)
    with open(os.path.join(opts.out, "%s-raw.json" % opts.compiler), "w") as f:
        json.dump({"compiler": opts.compiler, "seconds": opts.seconds, "reps": reps}, f)
    cmd_report(opts)


def welch(xs, ys):
    """Welch's t statistic and the two-sided 95% critical value."""
    n, m = len(xs), len(ys)
    mx, my = sum(xs) / n, sum(ys) / m
    vx = sum((x - mx) ** 2 for x in xs) / (n - 1)
    vy = sum((y - my) ** 2 for y in ys) / (m - 1)
    se2 = vx / n + vy / m
    if se2 == 0:
        return (0.0 if mx == my else math.copysign(math.inf, mx - my)), 2.0
    df = se2 ** 2 / ((vx / n) ** 2 / (n - 1) + (vy / m) ** 2 / (m - 1))
    crit = 1.96 + 2.5 / max(df, 1.0)  # close to Student's t for df >= 10
    return (mx - my) / math.sqrt(se2), crit


def cmd_report(opts):
    with open(os.path.join(opts.out, "%s-raw.json" % opts.compiler)) as f:
        raw = json.load(f)
    gp = [r for r in raw["reps"] if r["mode"] == "gp"]
    nogp = [r for r in raw["reps"] if r["mode"] == "nogp"]
    names = sorted({k for r in raw["reps"] for k in r["counters"]})
    rows, cats, logs, logs_per_test = [], {"better": 0, "worse": 0, "comparable": 0}, [], []
    for name in names:
        xs = [r["counters"].get(name, 0) for r in gp]
        ys = [r["counters"].get(name, 0) for r in nogp]
        mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
        t, crit = welch(xs, ys)
        cat = "better" if t > crit else "worse" if t < -crit else "comparable"
        cats[cat] += 1
        ratio = mx / my if my > 0 else None
        if mx > 0 and my > 0:
            logs.append(math.log(mx / my))
        # The same comparison per test instead of per unit of time: the two
        # modes produce tests of different size, so both views are reported.
        px = sum(r["counters"].get(name, 0) / max(1, r["tests"]) for r in gp) / len(gp)
        py = sum(r["counters"].get(name, 0) / max(1, r["tests"]) for r in nogp) / len(nogp)
        if px > 0 and py > 0:
            logs_per_test.append(math.log(px / py))
        rows.append({"counter": name, "mean_with_policies": round(mx, 2),
                     "mean_without_policies": round(my, 2),
                     "ratio": round(ratio, 3) if ratio is not None else None,
                     "t": round(t, 2) if math.isfinite(t) else str(t), "verdict": cat})
    report = {
        "compiler": opts.compiler,
        "repetitions_per_mode": len(gp),
        "seconds_per_repetition": raw["seconds"],
        "tests_with_policies": sum(r["tests"] for r in gp),
        "tests_without_policies": sum(r["tests"] for r in nogp),
        "counters": len(names),
        "policies_better": cats["better"],
        "policies_worse": cats["worse"],
        "comparable": cats["comparable"],
        "only_with_policies": sum(1 for r in rows if r["mean_without_policies"] == 0),
        "only_without_policies": sum(1 for r in rows if r["mean_with_policies"] == 0),
        "geometric_mean_ratio": round(math.exp(sum(logs) / len(logs)), 3) if logs else None,
        "geometric_mean_ratio_per_test": (round(math.exp(sum(logs_per_test) / len(logs_per_test)), 3)
                                          if logs_per_test else None),
        "rows": rows,
    }
    with open(os.path.join(opts.out, "%s-report.json" % opts.compiler), "w") as f:
        json.dump(report, f, indent=1)
    print(json.dumps({k: v for k, v in report.items() if k != "rows"}, indent=1))
    ranked = sorted((r for r in rows if r["ratio"]), key=lambda r: -r["ratio"])
    print("highest ratios:")
    for r in ranked[:8]:
        print("  %-55s %8.2f  %s" % (r["counter"][:55], r["ratio"], r["verdict"]))
    print("lowest ratios:")
    for r in ranked[-8:]:
        print("  %-55s %8.2f  %s" % (r["counter"][:55], r["ratio"], r["verdict"]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "report"):
        p = sub.add_parser(name)
        p.add_argument("--compiler", choices=("gcc", "clang"), required=True)
        p.add_argument("--out", required=True)
        if name == "run":
            p.add_argument("--reps", type=int, default=30, help="repetitions per mode")
            p.add_argument("--seconds", type=float, default=15, help="length of one repetition")
            p.add_argument("--jobs", type=int, default=3)
    opts = ap.parse_args()
    (cmd_run if opts.cmd == "run" else cmd_report)(opts)


if __name__ == "__main__":
    main()
