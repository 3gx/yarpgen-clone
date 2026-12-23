#!/usr/bin/env python3
"""Fingerprint a failure so that tests hitting the same bug land in one bucket.

  python3 harness/classify.py --dir out/campaign/failures/wrong_code/1234 --bad "clang-24 -O3"
  python3 harness/classify.py --dir out/campaign/failures/ice/99 --bad "gcc-17 -O3"

Bugs follow a power law: a few are hit constantly and would bury the rare
ones (paper, section 3.4). The fingerprint is:

  crash        the stable part of the compiler's error message
  wrong code   the transformation whose removal makes the miscompilation
               disappear (Whalley's idea, as in the paper):
                 clang  the first pass at which -opt-bisect-limit turns the
                        output wrong
                 gcc    the optimization flags that hide the bug when turned
                        off one at a time

A fingerprint is a useful label, not a proof that two tests share a root
cause. The result is printed and written to DIR/bucket.txt.
"""
import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ICE_RE = re.compile(
    r"internal compiler error.*|Assertion .*failed.*|LLVM ERROR.*|.*error in backend.*"
    r"|UNREACHABLE executed.*|.*Bad machine code.*|Segmentation fault.*")
BISECT_RE = re.compile(r"BISECT: running pass \((\d+)\) (.*)")


def run(cmd, cwd, timeout=300):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout)
        return p.returncode, p.stdout.decode(errors="replace"), p.stderr.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return None, "", "timeout"


def ice_signature(text):
    m = ICE_RE.search(text)
    if not m:
        return None
    return re.split(r", at |:\d", m.group(0).strip())[0][:160]


SOURCES = ["func.c", "driver.c"]  # replaced in main() for C++


def output_with(work, bad, func_flags, driver_flags=()):
    """Build func.c and driver.c with the suspect compiler plus extra flags and
    return what the program prints (None if anything fails)."""
    for src, extra in ((SOURCES[0], func_flags), (SOURCES[1], driver_flags)):
        rc, _, _ = run(bad + ["-w", "-c", src, "-o", src + ".o"] + list(extra), work)
        if rc != 0:
            return None
    rc, _, _ = run(bad + [SOURCES[0] + ".o", SOURCES[1] + ".o", "-o", "prog"], work)
    if rc != 0:
        return None
    rc, out, _ = run(["./prog"], work, timeout=20)
    return out.strip() if rc == 0 else None


def classify_clang(work, bad, expected):
    _, _, err = run(bad + ["-w", "-c", SOURCES[0], "-o", "/dev/null", "-mllvm", "-opt-bisect-limit=-1"], work)
    passes = dict((int(n), name) for n, name in BISECT_RE.findall(err))
    if not passes:
        return "wrong-code: clang: no bisectable passes ran"
    hi = max(passes)

    def bad_at(n):
        return output_with(work, bad, ["-mllvm", "-opt-bisect-limit=%d" % n]) != expected

    if bad_at(0):
        return "wrong-code: clang: wrong even with all optional passes skipped (code generation or a mandatory pass)"
    if not bad_at(hi):
        return "wrong-code: clang: not reproducible under -opt-bisect-limit"
    lo = 0  # invariant: correct at lo, wrong at hi
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if bad_at(mid):
            hi = mid
        else:
            lo = mid
    name = re.sub(r" on .*$", "", passes.get(hi, "pass %d" % hi))
    return "wrong-code: clang: first bad pass: %s" % name


def classify_gcc(work, bad, expected):
    _, out, _ = run(bad + ["-Q", "--help=optimizers"], work)
    flags = [m.group(1) for m in re.finditer(r"^\s+-f([a-z0-9-]+)\s+\[enabled\]", out, re.M)]
    hiding = [f for f in flags if output_with(work, bad, ["-fno-" + f]) == expected]
    if not hiding:
        return "wrong-code: gcc: no single optimization flag hides it"
    return "wrong-code: gcc: hidden by -fno-" + ", -fno-".join(sorted(hiding)[:6])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dir", required=True, help="directory with the test: func, driver, init.h")
    ap.add_argument("--lang", choices=("c", "c++"), default="c", help="language of the test")
    ap.add_argument("--bad", required=True, help='failing compiler command, e.g. "clang-24 -O3"')
    opts = ap.parse_args()
    bad = shlex.split(opts.bad)
    cxx = opts.lang == "c++"
    if cxx:
        SOURCES[:] = ["func.cpp", "driver.cpp"]
    reference = ["g++-17", "-std=c++17", "-O0"] if cxx else ["gcc-17", "-O0"]
    work = tempfile.mkdtemp(prefix="classify-")
    try:
        for f in SOURCES + ["init.h"]:
            shutil.copy(os.path.join(opts.dir, f), work)
        text = ""
        for src in SOURCES:
            rc, out, err = run(bad + ["-w", "-c", src, "-o", "/dev/null"], work)
            if rc != 0:
                text += out + err
        if text:
            bucket = "crash: " + (ice_signature(text) or "unrecognized compiler failure")
        else:
            # The reference is GCC -O0 (the campaign has already checked it
            # against Clang -O0 and the generator's prediction).
            expected = output_with(work, reference, [])
            if expected is None:
                sys.exit("the reference build failed")
            if output_with(work, bad, []) == expected:
                bucket = "not reproducible: the suspect configuration agrees with the reference"
            elif any("clang" in os.path.basename(a) for a in bad):
                bucket = classify_clang(work, bad, expected)
            else:
                bucket = classify_gcc(work, bad, expected)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print(bucket)
    with open(os.path.join(opts.dir, "bucket.txt"), "w") as f:
        f.write(bucket + "\n")


if __name__ == "__main__":
    main()
