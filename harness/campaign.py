#!/usr/bin/env python3
"""Differential-testing campaign: generate, compile, run, compare.

Run inside the container (docker/run.sh):

  python3 harness/campaign.py run --minutes 10 --jobs 8 --out out/campaign
  python3 harness/campaign.py summary --out out/campaign

A later `run` with the same --out continues with fresh seeds and adds to the
same results. Standard library only.
"""
import argparse
import glob
import json
import math
import multiprocessing
import os
import re
import resource
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# YARPGEN_BIN selects another generator build, e.g. one under test.
GEN = os.environ.get("YARPGEN_BIN") or os.path.join(ROOT, "build", "yarpgen")

ICE_RE = re.compile(
    r"internal compiler error|Please submit a full bug report|PLEASE submit a bug report"
    r"|Assertion .*failed|LLVM ERROR|error in backend|Stack dump:|Segmentation fault"
    r"|Bad machine code|UNREACHABLE executed")
OOM_RE = re.compile(r"out of memory|virtual memory exhausted|[Cc]annot allocate memory|bad_alloc")

META_KEYS = ("expr_nodes", "stmts", "nodes", "ops", "rewrites", "contexts", "const_contexts",
             "consts", "consts_reused", "cse_added", "cse_reused", "variables", "functions")


def load_config(path):
    """Read a compiler matrix and derive what follows from its language."""
    with open(path) as f:
        cfg = json.load(f)
    cxx = cfg.get("language", "c") == "c++"
    cfg["sources"] = ["func.cpp", "driver.cpp"] if cxx else ["func.c", "driver.c"]
    cfg["gen_args"] = ["--std", "c++"] if cxx else []
    return cfg


def cpu_now():
    r = resource.getrusage(resource.RUSAGE_CHILDREN)
    return r.ru_utime + r.ru_stime


def limit_compiler_memory():
    lim = 3 << 30  # a runaway compiler must not take the 8 GB container down
    resource.setrlimit(resource.RLIMIT_AS, (lim, lim))


def run_cmd(cmd, cwd, timeout, preexec=None):
    """Returns (returncode or None on timeout, stdout, stderr, cpu seconds)."""
    t0 = cpu_now()
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout, preexec_fn=preexec)
        res = (p.returncode, p.stdout.decode(errors="replace"), p.stderr.decode(errors="replace"))
    except subprocess.TimeoutExpired:
        res = (None, "", "timeout")
    return res + (cpu_now() - t0,)


def build_and_run(name, cmd, d, cfg):
    """Compile both files with one configuration and run the result.

    Returns (status, log, compile cpu, run cpu, program output).
    """
    rc, _, err, tc = run_cmd(cmd + ["-w"] + cfg["sources"] + ["-o", name], d,
                             cfg["compile_timeout"], limit_compiler_memory)
    if rc is None:
        return "compile_timeout", err, tc, 0.0, None
    if rc != 0:
        if OOM_RE.search(err):
            st = "compile_oom"
        elif rc < 0 or ICE_RE.search(err):
            st = "ice"
        else:
            st = "rejected"
        return st, err[-4000:], tc, 0.0, None
    rc, out, err, tr = run_cmd(["./" + name], d, cfg["run_timeout"])
    if rc is None:
        return "run_timeout", "", tc, tr, None
    if rc != 0:
        return "run_crash", (out + err)[-4000:], tc, tr, None
    return "ran", "", tc, tr, out.strip()


def classify(status, cfg):
    """One outcome per test. Generator bugs outrank everything: they mean
    false positives."""
    vals = status.values()
    if "rejected" in vals:
        return "generator_bug"  # the generator wrote invalid C
    sans = [s for s in cfg["sanitizer"] if s in status]
    san_bad = [s for s in sans if status[s] in ("run_crash", "mismatch")]
    if san_bad:
        # Both sanitizers agreeing points at the generator; one alone may be
        # a sanitizer bug and needs a look.
        return "generator_bug" if len(san_bad) == len(sans) else "sanitizer_disagreement"
    refs = [r for r in cfg["reference"] if r in status]
    if refs and all(status[r] == "mismatch" for r in refs):
        return "generator_bug"  # every -O0 build disagrees with the prediction
    if "ice" in vals:
        return "ice"
    if any(v in ("mismatch", "run_crash", "run_timeout") for v in vals):
        return "wrong_code"
    if any(v in ("compile_timeout", "compile_oom", "flaky") for v in vals):
        return "resource"
    return "ok"


def test_one(seed, opts, cfg):
    d = os.path.join(opts.tmp, "t%d" % seed)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    # A fixed share of tests runs without policies (paper, end of section 4.3).
    policies = (seed % 100) >= opts.no_policies_percent
    gen_cmd = [GEN, "--seed", str(seed), "-o", d] + cfg["gen_args"]
    if not policies:
        gen_cmd.append("--no-policies")
    if opts.stmts:
        gen_cmd += ["--stmts", str(opts.stmts)]
    rec = {"seed": seed, "policies": policies, "status": {},
           "cpu": {"gen": 0.0, "compile": {}, "run": {}}}
    logs = {}
    rc, _, err, tg = run_cmd(gen_cmd, d, 60)
    rec["cpu"]["gen"] = tg
    if rc != 0:
        rec["outcome"] = "generator_bug"
        logs["generator"] = "exit %s\n%s" % (rc, err[-4000:])
    else:
        with open(os.path.join(d, "expected.txt")) as f:
            expected = f.read().strip()
        with open(os.path.join(d, "meta.json")) as f:
            meta = json.load(f)
        rec["meta"] = {k: meta[k] for k in META_KEYS}
        for name, cmd in cfg["configs"].items():
            st, log, tc, tr, out = build_and_run(name, cmd, d, cfg)
            if st != "ran":  # believe a failure only if it repeats
                st2, log2, tc2, tr2, out = build_and_run(name, cmd, d, cfg)
                tc, tr = tc + tc2, tr + tr2
                if st2 != st:
                    log = "first attempt: %s\n%s\nsecond attempt: %s\n%s" % (st, log, st2, log2)
                    st = "flaky"
            if st == "ran":
                st = "ok" if out == expected else "mismatch"
                if st == "mismatch":
                    log = "printed %s, predicted %s" % (out, expected)
            rec["status"][name] = st
            rec["cpu"]["compile"][name] = round(tc, 4)
            rec["cpu"]["run"][name] = round(tr, 4)
            if st != "ok":
                logs[name] = log
        rec["outcome"] = classify(rec["status"], cfg)
    if rec["outcome"] != "ok":
        keep = os.path.join(opts.out, "failures", rec["outcome"], str(seed))
        shutil.rmtree(keep, ignore_errors=True)
        os.makedirs(os.path.dirname(keep), exist_ok=True)
        with open(os.path.join(d, "failure.txt"), "w") as f:
            f.write("seed %d, policies %s, outcome %s\n" % (seed, policies, rec["outcome"]))
            f.write(json.dumps(rec["status"], indent=1) + "\n")
            for name, log in logs.items():
                f.write("\n==== %s: %s\n%s\n" % (name, " ".join(cfg["configs"].get(name, [])), log))
        for exe in cfg["configs"]:
            try:
                os.remove(os.path.join(d, exe))
            except OSError:
                pass
        shutil.copytree(d, keep)
    shutil.rmtree(d, ignore_errors=True)
    return rec


def worker(w, opts, cfg, start_seed, deadline, quota):
    seed = start_seed + w
    done = 0
    with open(os.path.join(opts.out, "results-w%02d.jsonl" % w), "a") as f:
        while time.time() < deadline and (quota == 0 or done < quota):
            rec = test_one(seed, opts, cfg)
            rec["maxrss_kb"] = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
            f.write(json.dumps(rec) + "\n")
            f.flush()
            seed += opts.jobs
            done += 1


def load(out):
    recs = []
    for path in sorted(glob.glob(os.path.join(out, "results-w*.jsonl"))):
        with open(path) as f:
            for line in f:
                line = line.strip()
                if line:
                    recs.append(json.loads(line))
    return recs


def cmd_run(opts):
    if not os.path.exists(GEN):
        sys.exit("build the generator first: %s is missing" % GEN)
    if opts.jobs > 8:
        sys.exit("at most 8 jobs (AGENTS.md, rule 5)")
    cfg = load_config(opts.config)
    os.makedirs(opts.out, exist_ok=True)
    os.makedirs(opts.tmp, exist_ok=True)
    start_seed = opts.seed_base
    if start_seed == 0:  # continue after the highest seed already recorded
        start_seed = max([r["seed"] for r in load(opts.out)] or [0]) + 1
    t0 = time.time()
    deadline = t0 + opts.minutes * 60
    quota = math.ceil(opts.tests / opts.jobs) if opts.tests else 0
    procs = [multiprocessing.Process(target=worker, args=(w, opts, cfg, start_seed, deadline, quota))
             for w in range(opts.jobs)]
    for p in procs:
        p.start()
    for p in procs:
        p.join()
    with open(os.path.join(opts.out, "runs.jsonl"), "a") as f:
        f.write(json.dumps({"start": t0, "wall_seconds": round(time.time() - t0, 1),
                            "jobs": opts.jobs, "start_seed": start_seed,
                            "config": opts.config}) + "\n")
    summary = cmd_summary(opts)
    if opts.require_clean and set(summary["outcomes"]) != {"ok"}:
        sys.exit("not clean: %s" % summary["outcomes"])


def share(d):
    tot = sum(d.values())
    return {k: (v / tot if tot else 0.0) for k, v in d.items()}


def entropy(d):
    return -sum(p * math.log2(p) for p in share(d).values() if p > 0)


def diversity(recs):
    """Generator-side diversity for one group of tests."""
    metas = [r["meta"] for r in recs if "meta" in r]
    if not metas:
        return None
    ops, rew = {}, {}
    for m in metas:
        for k, v in m["ops"].items():
            ops[k] = ops.get(k, 0) + v
        for k, v in m["rewrites"].items():
            rew[k] = rew.get(k, 0) + v
    n = len(metas)
    # How much tests differ from each other: spread of each operator's share.
    spread = []
    for k in ops:
        xs = [share(m["ops"])[k] for m in metas]
        mean = sum(xs) / n
        spread.append(math.sqrt(sum((x - mean) ** 2 for x in xs) / n))
    total_ops = sum(ops.values())
    return {
        "tests": n,
        "mean_expr_nodes": round(sum(m["expr_nodes"] for m in metas) / n, 1),
        "mean_statements": round(sum(sum(m["stmts"].values()) for m in metas) / n, 1),
        "operator_share": {k: round(v, 4) for k, v in share(ops).items()},
        "operator_entropy_overall_bits": round(entropy(ops), 3),
        "operator_entropy_per_test_bits": round(sum(entropy(m["ops"]) for m in metas) / n, 3),
        "operator_share_spread_across_tests": round(sum(spread) / len(spread), 4),
        "rewrites_per_1000_operators": round(1000 * sum(rew.values()) / max(1, total_ops), 2),
        "rewrites_by_operator": {k: v for k, v in rew.items() if v},
        "contexts_per_test": round(sum(sum(m["contexts"].values()) for m in metas) / n, 2),
        "reused_subexpressions_per_test": round(sum(m["cse_reused"] for m in metas) / n, 2),
        "reused_constants_share": round(sum(m["consts_reused"] for m in metas)
                                        / max(1, sum(m["consts"] for m in metas)), 4),
    }


def cmd_summary(opts):
    recs = load(opts.out)
    if not recs:
        sys.exit("no results in %s" % opts.out)
    cfg = load_config(opts.config)
    n = len(recs)
    outcomes, per_cfg = {}, {}
    cpu_gen, cpu_c, cpu_r = 0.0, {}, {}
    for r in recs:
        outcomes[r["outcome"]] = outcomes.get(r["outcome"], 0) + 1
        cpu_gen += r["cpu"]["gen"]
        for name, st in r["status"].items():
            per_cfg.setdefault(name, {})
            per_cfg[name][st] = per_cfg[name].get(st, 0) + 1
            cpu_c[name] = cpu_c.get(name, 0.0) + r["cpu"]["compile"].get(name, 0.0)
            cpu_r[name] = cpu_r.get(name, 0.0) + r["cpu"]["run"].get(name, 0.0)
    cpu_total = cpu_gen + sum(cpu_c.values()) + sum(cpu_r.values())
    wall = 0.0
    runs_path = os.path.join(opts.out, "runs.jsonl")
    if os.path.exists(runs_path):
        with open(runs_path) as f:
            wall = sum(json.loads(line)["wall_seconds"] for line in f if line.strip())
    sans = cfg["sanitizer"]
    checked = sum(1 for r in recs if sans and all(r["status"].get(s) == "ok" for s in sans)
                  and all(r["status"].get(x) == "ok" for x in cfg["reference"]))
    gen_bugs = outcomes.get("generator_bug", 0) + outcomes.get("sanitizer_disagreement", 0)
    summary = {
        "tests": n,
        "wall_seconds": wall,
        "tests_per_hour": round(n / wall * 3600) if wall else None,
        "outcomes": outcomes,
        "status_by_configuration": per_cfg,
        "ub_freedom": {
            "tests_clean_under_sanitizers_and_matching_prediction": checked,
            "generator_bugs": gen_bugs,
            "upper_bound_95": round(3.0 / checked, 6) if checked and not gen_bugs else None,
        },
        "cpu_seconds": round(cpu_total, 1),
        "cpu_share": {
            "generation": round(cpu_gen / cpu_total, 4),
            "compile": {k: round(v / cpu_total, 4) for k, v in cpu_c.items()},
            "run": {k: round(v / cpu_total, 5) for k, v in cpu_r.items()},
        },
        "peak_child_rss_mb": round(max(r.get("maxrss_kb", 0) for r in recs) / 1024),
        "diversity_with_policies": diversity([r for r in recs if r["policies"]]),
        "diversity_without_policies": diversity([r for r in recs if not r["policies"]]),
    }
    with open(os.path.join(opts.out, "summary.json"), "w") as f:
        json.dump(summary, f, indent=1)
    brief = dict(summary)
    for k in ("diversity_with_policies", "diversity_without_policies"):
        if brief[k]:
            brief[k] = {x: y for x, y in brief[k].items()
                        if x not in ("operator_share", "rewrites_by_operator")}
    print(json.dumps(brief, indent=1))
    return summary


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "summary"):
        p = sub.add_parser(name)
        p.add_argument("--out", required=True, help="campaign directory (results accumulate here)")
        p.add_argument("--config", default=os.path.join(ROOT, "configs", "default.json"))
        if name == "run":
            p.add_argument("--minutes", type=float, default=10, help="wall-clock limit")
            p.add_argument("--tests", type=int, default=0, help="stop after about this many tests (0: time only)")
            p.add_argument("--jobs", type=int, default=8, help="parallel workers, at most 8")
            p.add_argument("--tmp", default="/tmp/yarpgen-campaign", help="scratch directory inside the container")
            p.add_argument("--seed-base", type=int, default=0, help="first seed (0: continue after the last recorded)")
            p.add_argument("--no-policies-percent", type=int, default=20,
                           help="percent of tests generated without policies")
            p.add_argument("--stmts", type=int, default=0, help="statements per test (0: generator default)")
            p.add_argument("--require-clean", action="store_true",
                           help="exit with an error unless every test is ok (self-test)")
    opts = ap.parse_args()
    (cmd_run if opts.cmd == "run" else cmd_summary)(opts)


if __name__ == "__main__":
    main()
