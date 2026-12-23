#!/usr/bin/env python3
"""Approximate code coverage of the packaged compilers (paper section 4.5).

The paper used compilers built with coverage instrumentation. Building
compilers is not allowed here (AGENTS.md, rule 3), so this measures the
packaged binaries instead: each compilation runs under valgrind's callgrind,
which records every executed function and source line with the help of the
debug-symbol packages. The denominators come from the same debug files: the
function symbols and the DWARF line table.

  python3 harness/coverage.py run --compiler gcc --tests 12 --jobs 3 --out out/coverage
  python3 harness/coverage.py report --out out/coverage

Clang: functions and source lines of libLLVM (optimizer and code generator),
broken down by area, using the libllvm dbgsym package.

GCC: Debian ships no debug symbols for cc1 (its dbgsym packages cover only
the small driver programs), so there are no function names or lines to count.
The fallback is the share of cc1's machine instructions that were executed.
It has no per-area breakdown.

Limits: optimized binaries give approximate line attribution; files with the
same base name are merged; there are no branch or region numbers.
Standard library only; needs valgrind, binutils and libllvm24-dbgsym.
"""
import argparse
import glob
import json
import multiprocessing
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.environ.get("YARPGEN_BIN") or os.path.join(ROOT, "build", "yarpgen")

# First match wins. Patterns are searched in the source path.
AREAS = {
    "clang": [
        ("InstCombine (peephole)", r"lib/Transforms/InstCombine/"),
        ("Scalar transforms", r"lib/Transforms/Scalar/"),
        ("Vectorizers", r"lib/Transforms/Vectorize/"),
        ("Other IR transforms", r"lib/Transforms/"),
        ("Analysis", r"lib/Analysis/"),
        ("SelectionDAG", r"lib/CodeGen/SelectionDAG/"),
        ("Other code generation", r"lib/CodeGen/"),
        ("AArch64 backend", r"lib/Target/AArch64/"),
        ("Rest of libLLVM", r""),
    ],
    "gcc": [
        ("Folding and match.pd", r"gcc/(gimple-match|generic-match|gimple-fold|fold-const|match)"),
        ("Vectorizer", r"gcc/tree-vect"),
        ("Tree SSA optimizers", r"gcc/(tree-ssa|tree-vrp|gimple-ssa|gimple-range|value-range|range-op|tree-if-conv|tree-scalar|tree-cfg|tree-eh|tree-complex|tree-sra|ipa-)"),
        ("RTL optimizers", r"gcc/(combine|simplify-rtx|cse|gcse|fwprop|ifcvt|dse|ree|cprop|postreload|regcprop|late-combine|bb-reorder|cfgcleanup|cfgrtl)"),
        ("Register allocation", r"gcc/(ira|lra|reload)"),
        ("AArch64 backend", r"gcc/config/|gcc/insn-"),
        ("C front end", r"gcc/c/|gcc/c-family/"),
        ("Rest of cc1", r""),
    ],
}
COMPILE = {
    "gcc": ["gcc-17", "-O3", "-w", "-S", "func.c", "-o", "/dev/null"],
    "clang": ["clang-24", "-O3", "-w", "-c", "func.c", "-o", "/dev/null"],
}
ROW = re.compile(r"^(\S+)\s+(\d+)\s+0x[0-9a-f]+")


def target_object(compiler):
    """The binary whose coverage is measured."""
    if compiler == "gcc":
        return subprocess.run(["gcc-17", "-print-prog-name=cc1"], capture_output=True).stdout.decode().strip()
    out = subprocess.run("ldd $(readlink -f $(command -v clang-24)) | grep -o '/[^ ]*libLLVM[^ ]*'",
                         shell=True, capture_output=True).stdout.decode().split()
    return os.path.realpath(out[0]) if out else ""


def debug_file(obj):
    out = subprocess.run(["readelf", "-n", obj], capture_output=True).stdout.decode()
    m = re.search(r"Build ID: ([0-9a-f]+)", out)
    if not m:
        return None
    path = "/usr/lib/debug/.build-id/%s/%s.debug" % (m.group(1)[:2], m.group(1)[2:])
    return path if os.path.exists(path) else None


def area_of(compiler, path):
    for name, pattern in AREAS[compiler]:
        if re.search(pattern, path):
            return name
    return AREAS[compiler][-1][0]


def denominators(compiler, out_dir):
    """All function names and all (file, line) pairs that have code."""
    cache = os.path.join(out_dir, "%s-total.json" % compiler)
    if os.path.exists(cache):
        with open(cache) as f:
            return json.load(f)
    obj = target_object(compiler)
    dbg = debug_file(obj)
    if not dbg:
        sys.exit("no debug symbols for %s: install the matching dbgsym package" % obj)
    funcs = set()
    p = subprocess.Popen(["nm", "-C", "--defined-only", dbg], stdout=subprocess.PIPE, text=True,
                         errors="replace")
    for line in p.stdout:
        parts = line.rstrip("\n").split(" ", 2)
        if len(parts) == 3 and parts[1] in "tTwW":
            funcs.add(parts[2])
    p.wait()
    # objdump prints the full path of a file on a line of its own, followed by
    # that file's rows. The first column of a row is a truncated name, so only
    # the line number is taken from it.
    lines, where, current = {}, {}, ""
    p = subprocess.Popen(["objdump", "--dwarf=decodedline", dbg], stdout=subprocess.PIPE, text=True,
                         errors="replace")
    for line in p.stdout:
        line = line.rstrip("\n")
        m = ROW.match(line)
        if m:
            n = int(m.group(2))
            if current and n > 0:
                base = os.path.basename(current)
                lines.setdefault(base, set()).add(n)
                where.setdefault(base, current)
        elif line.endswith(":") and " " not in line:
            current = line[:-1]
    p.wait()
    total = {"object": obj, "functions": sorted(funcs),
             "lines": {b: sorted(v) for b, v in lines.items()}, "where": where}
    with open(cache, "w") as f:
        json.dump(total, f)
    return total


def text_instructions(obj):
    """Number of instructions in the executable sections (AArch64: 4 bytes each)."""
    out = subprocess.run(["readelf", "-S", "-W", obj], capture_output=True).stdout.decode()
    size = 0
    for line in out.splitlines():
        m = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)\s+[0-9a-f]+\s+(\S+)", line)
        if m and "X" in m.group(3):
            size += int(m.group(2), 16)
    return size // 4


def parse_callgrind_instr(path, want):
    """Addresses of the executed instructions of one object (--dump-instr=yes)."""
    addrs, in_obj = set(), False
    with open(path, errors="replace") as f:
        for line in f:
            if line.startswith("0x"):
                if in_obj:
                    addrs.add(int(line.split(" ", 1)[0], 16))
            elif line.startswith("ob="):
                in_obj = want in line
    return addrs


def parse_callgrind(path, want):
    """Executed function names and (file base name, line) pairs of one object."""
    funcs, lines = set(), set()
    in_obj, cur_file, skip_cost = False, "", False
    with open(path, errors="replace") as f:
        for line in f:
            c = line[0] if line else ""
            if c.isdigit() or c in "+-*":
                if in_obj and c.isdigit():
                    lines.add((cur_file, int(line.split(" ", 1)[0])))
                continue
            if line.startswith("ob="):
                in_obj = want in line
            elif line.startswith(("fl=", "fi=", "fe=")):
                cur_file = os.path.basename(line[3:].strip())
            elif line.startswith("fn="):
                if in_obj:
                    funcs.add(line[3:].strip())
    return funcs, lines


def one_test(task):
    index, compiler, tmp, stmts = task
    d = os.path.join(tmp, "v%d" % index)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    policies = index % 2 == 0
    cmd = [GEN, "--seed", str(20_000_000 + index), "-o", d, "--stmts", str(stmts)]
    subprocess.run(cmd + ([] if policies else ["--no-policies"]), check=True, capture_output=True)
    extra = ["--dump-instr=yes"] if compiler == "gcc" else []
    subprocess.run(["valgrind", "--tool=callgrind", "--trace-children=yes", "--compress-strings=no",
                    "--compress-pos=no", "--callgrind-out-file=" + os.path.join(d, "cg.%p")]
                   + extra + COMPILE[compiler], cwd=d, capture_output=True, timeout=3600)
    funcs, lines = set(), set()
    for path in glob.glob(os.path.join(d, "cg.*")):
        if compiler == "gcc":
            lines |= parse_callgrind_instr(path, "/cc1")
        else:
            fs, ls = parse_callgrind(path, "libLLVM")
            funcs |= fs
            lines |= ls
    shutil.rmtree(d, ignore_errors=True)
    return policies, sorted(funcs), sorted(lines)


def run_instructions(opts):
    """GCC: instruction coverage of the stripped cc1."""
    obj = target_object("gcc")
    total = text_instructions(obj)
    tmp = "/tmp/yarpgen-coverage-gcc"
    with multiprocessing.Pool(opts.jobs) as pool:
        results = pool.map(one_test, [(i, "gcc", tmp, opts.stmts) for i in range(opts.tests)], chunksize=1)
    groups = {"with policies": [r for r in results if r[0]],
              "without policies": [r for r in results if not r[0]], "all tests": results}
    report = {"compiler": "gcc", "object": obj, "tests": len(results), "kind": "instructions",
              "statements_per_test": opts.stmts, "total_instructions": total, "groups": {},
              "growth": []}
    for name, rs in groups.items():
        report["groups"][name] = {"tests": len(rs),
                                  "instructions": len(set().union(*[set(r[2]) for r in rs])) if rs else 0}
    seen = set()
    for i, r in enumerate(results, 1):
        seen |= set(r[2])
        report["growth"].append([i, len(seen)])
    with open(os.path.join(opts.out, "gcc-coverage.json"), "w") as f:
        json.dump(report, f, indent=1)
    cmd_report(opts)


def cmd_run(opts):
    if opts.jobs > 8:
        sys.exit("at most 8 jobs (AGENTS.md, rule 5)")
    os.makedirs(opts.out, exist_ok=True)
    if opts.compiler == "gcc":
        return run_instructions(opts)
    total = denominators(opts.compiler, opts.out)
    tmp = "/tmp/yarpgen-coverage-%s" % opts.compiler
    tasks = [(i, opts.compiler, tmp, opts.stmts) for i in range(opts.tests)]
    with multiprocessing.Pool(opts.jobs) as pool:
        results = pool.map(one_test, tasks, chunksize=1)
    all_funcs = set(total["functions"])
    all_lines = {(b, n) for b, ns in total["lines"].items() for n in ns}
    groups = {"with policies": [r for r in results if r[0]],
              "without policies": [r for r in results if not r[0]], "all tests": results}
    report = {"compiler": opts.compiler, "object": total["object"], "tests": len(results),
              "statements_per_test": opts.stmts, "total_functions": len(all_funcs),
              "total_lines": len(all_lines), "groups": {}, "areas": [], "growth": []}
    for name, rs in groups.items():
        fs = set().union(*[set(r[1]) for r in rs]) if rs else set()
        ls = set().union(*[set(map(tuple, r[2])) for r in rs]) if rs else set()
        report["groups"][name] = {"tests": len(rs), "functions": len(fs & all_funcs),
                                  "lines": len(ls & all_lines)}
    covered = set().union(*[set(map(tuple, r[2])) for r in results]) & all_lines
    by_area = {}
    for base, ns in total["lines"].items():
        area = area_of(opts.compiler, total["where"].get(base, base))
        tot, cov = by_area.setdefault(area, [0, 0])
        by_area[area] = [tot + len(ns), cov + sum(1 for n in ns if (base, n) in covered)]
    for name, _ in AREAS[opts.compiler]:
        if name in by_area:
            report["areas"].append({"area": name, "lines": by_area[name][0], "covered": by_area[name][1]})
    seen = set()
    for i, r in enumerate(results, 1):
        seen |= set(map(tuple, r[2])) & all_lines
        report["growth"].append([i, len(seen)])
    with open(os.path.join(opts.out, "%s-coverage.json" % opts.compiler), "w") as f:
        json.dump(report, f, indent=1)
    cmd_report(opts)


def cmd_report(opts):
    md = ["## Approximate coverage of the packaged compilers\n",
          "Measured with valgrind (callgrind) and the debug-symbol packages; see "
          "`harness/coverage.py` for the limits of this approximation.\n"]
    for compiler in ("gcc", "clang"):
        path = os.path.join(opts.out, "%s-coverage.json" % compiler)
        if not os.path.exists(path):
            continue
        with open(path) as f:
            r = json.load(f)
        md.append("### %s: `%s`, %d tests at -O3, %d statements each\n"
                  % (compiler, r["object"], r["tests"], r["statements_per_test"]))
        if r.get("kind") == "instructions":
            md.append("No debug symbols are packaged for this binary, so the unit is the machine "
                      "instruction.\n")
            md.append("| Tests | Instructions executed | of %d |\n|---|---|---|" % r["total_instructions"])
            for name, g in r["groups"].items():
                md.append("| %s (%d) | %d | %.2f%% |" % (
                    name, g["tests"], g["instructions"],
                    100.0 * g["instructions"] / max(1, r["total_instructions"])))
            g = r["growth"]
            md.append("\nInstructions executed after 1 test: %d; after %d tests: %d.\n"
                      % (g[0][1], g[-1][0], g[-1][1]))
            continue
        md.append("| Tests | Functions executed | of %d | Lines executed | of %d |\n|---|---|---|---|---|"
                  % (r["total_functions"], r["total_lines"]))
        for name, g in r["groups"].items():
            md.append("| %s (%d) | %d | %.2f%% | %d | %.2f%% |" % (
                name, g["tests"], g["functions"], 100.0 * g["functions"] / max(1, r["total_functions"]),
                g["lines"], 100.0 * g["lines"] / max(1, r["total_lines"])))
        md.append("\n| Area | Lines with code | Executed | Share |\n|---|---|---|---|")
        for a in r["areas"]:
            md.append("| %s | %d | %d | %.1f%% |" % (a["area"], a["lines"], a["covered"],
                                                     100.0 * a["covered"] / max(1, a["lines"])))
        g = r["growth"]
        md.append("\nLines executed after 1 test: %d; after %d tests: %d.\n" % (g[0][1], g[-1][0], g[-1][1]))
    text = "\n".join(md)
    with open(os.path.join(opts.out, "coverage.md"), "w") as f:
        f.write(text)
    print(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "report"):
        p = sub.add_parser(name)
        p.add_argument("--out", required=True)
        if name == "run":
            p.add_argument("--compiler", choices=("gcc", "clang"), required=True)
            p.add_argument("--tests", type=int, default=12)
            p.add_argument("--jobs", type=int, default=3)
            p.add_argument("--stmts", type=int, default=80, help="statements per test")
    opts = ap.parse_args()
    (cmd_run if opts.cmd == "run" else cmd_report)(opts)


if __name__ == "__main__":
    main()
