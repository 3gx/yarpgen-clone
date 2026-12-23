#!/usr/bin/env python3
"""Small real-compiler smoke test for the parallel campaign harness."""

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
    campaign = Path(__file__).resolve().parents[1] / "scripts" / "campaign.py"
    result = subprocess.run([
        "python3", campaign,
        "--generator", args.generator.resolve(),
        "--output", root / "campaign",
        "--tests", "2",
        "--workers", "2",
        "--statements", "8",
    ], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=240, check=False)
    if result.returncode != 0:
        print(result.stdout, file=sys.stderr)
        print(result.stderr, file=sys.stderr)
        return 1
    summary = json.loads((root / "campaign" / "summary.json").read_text())
    if summary["total_cases"] != 4 or summary["status_counts"] != {"success": 4}:
        print(f"unexpected campaign summary: {summary}\n{result.stdout}", file=sys.stderr)
        return 1
    if summary["unique_candidate_failures"] != 0 or summary["candidate_clusters"] != {}:
        print(f"unexpected candidate clusters: {summary}", file=sys.stderr)
        return 1
    shutil.rmtree(root)
    print("parallel campaign smoke test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
