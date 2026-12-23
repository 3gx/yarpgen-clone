#!/usr/bin/env python3
"""Smoke test for matched policy evaluation and optimization-record parsing."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--generator", required=True, type=Path)
    parser.add_argument("--work-dir", required=True, type=Path)
    args = parser.parse_args()
    root = args.work_dir.resolve()
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    evaluator = Path(__file__).resolve().parents[1] / "scripts" / "evaluate.py"
    result = subprocess.run([
        "python3", evaluator,
        "--generator", args.generator.resolve(),
        "--output", root / "evaluation",
        "--seeds", "2",
        "--repetitions", "1",
        "--workers", "2",
    ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=240, check=False)
    if result.returncode != 0:
        print(result.stdout, result.stderr, file=sys.stderr)
        return 1
    summary = json.loads((root / "evaluation" / "summary.json").read_text())
    for label in ("on", "off"):
        data = summary["policies"][label]
        if data["cases"] != 2 or data["valid_cases"] != 2 or data["invalid_cases"] != 0:
            print(f"invalid evaluation summary: {summary}", file=sys.stderr)
            return 1
    if not (root / "evaluation" / "report.md").is_file():
        print("evaluation report was not generated", file=sys.stderr)
        return 1
    shutil.rmtree(root)
    print("policy evaluation smoke test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
