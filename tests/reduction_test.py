#!/usr/bin/env python3
"""Exercise the complete UB-gated C-Reduce workflow on a synthetic case."""

import argparse
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys


def run(command, cwd, timeout=60):
    return subprocess.run(
        [str(part) for part in command],
        cwd=cwd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
        check=False,
        env=os.environ.copy(),
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--work-dir", required=True, type=Path)
    args = parser.parse_args()
    root = args.work_dir.resolve()
    if root.exists():
        shutil.rmtree(root)
    case = root / "case"
    case.mkdir(parents=True)
    (case / "test.h").write_text(
        "#ifndef TEST_H\n#define TEST_H\nextern int out;\nvoid test_0(void);\n#endif\n"
    )
    (case / "driver.c").write_text(
        '#include <stdio.h>\n#include "test.h"\nint out;\n'
        'int main(void) { test_0(); printf("%d\\n", out); return 0; }\n'
    )
    (case / "func.c").write_text(
        '#include "test.h"\n#ifndef VALUE\n#define VALUE 0\n#endif\n'
        "void test_0(void) { out = VALUE; }\n"
    )

    campaign_path = Path(__file__).resolve().parents[1] / "scripts" / "campaign.py"
    spec = importlib.util.spec_from_file_location("campaign", campaign_path)
    campaign = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(campaign)
    target = {"compiler": "gcc", "flags": ["-O0", "-DVALUE=1"]}
    reference = {"compiler": "clang", "flags": ["-O0", "-DVALUE=2"]}
    campaign.write_reduction_artifacts(
        case,
        "c",
        "wrong_code",
        target,
        reference,
        {"target": "1", "reference": "2"},
    )

    original = run(["./reproduce.sh"], case)
    if original.returncode != 0:
        print(f"original synthetic case is not interesting:\n{original.stdout}{original.stderr}", file=sys.stderr)
        return 1
    reduced = run(["./reduce.sh"], case, timeout=300)
    if reduced.returncode != 0:
        print(f"C-Reduce workflow failed:\n{reduced.stdout}{reduced.stderr}", file=sys.stderr)
        return 1
    verified = run(["./reproduce.sh"], case)
    if verified.returncode != 0:
        print(f"reduced case is not interesting:\n{verified.stdout}{verified.stderr}", file=sys.stderr)
        return 1

    unsafe_bodies = {
        "division by zero": "void test_0(void) { int zero = 0; out = VALUE / zero; }\n",
        "uninitialized read": (
            "void test_0(void) { long uninitialized; out = VALUE; "
            "if (uninitialized) { out = VALUE; } }\n"
        ),
    }
    for name, body in unsafe_bodies.items():
        (case / "func.c").write_text(
            '#include "test.h"\n#ifndef VALUE\n#define VALUE 0\n#endif\n' + body
        )
        unsafe = run(["./reproduce.sh"], case)
        if unsafe.returncode == 0:
            print(f"UB-introducing candidate ({name}) was incorrectly accepted", file=sys.stderr)
            return 1
        if "sanitizer" not in (unsafe.stdout + unsafe.stderr).lower():
            print(f"UB candidate failed for an unexpected reason:\n{unsafe.stdout}{unsafe.stderr}", file=sys.stderr)
            return 1
    print("reduction preserved the signature and rejected injected UB and uninitialized reads")
    shutil.rmtree(root)
    return 0


if __name__ == "__main__":
    sys.exit(main())
