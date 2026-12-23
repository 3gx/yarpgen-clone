#!/usr/bin/env python3
"""Matched generation-policy A/B evaluation using packaged compiler records."""

import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import math
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time


def invoke(command, timeout=60):
    try:
        result = subprocess.run(
            [str(part) for part in command],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
            check=False,
        )
        return result.returncode, result.stdout, result.stderr
    except subprocess.TimeoutExpired:
        return 124, "", "timeout"


def parse_gcc_record(path):
    if not path.is_file():
        return 0
    return sum(1 for line in path.read_text(errors="replace").splitlines() if ": optimized:" in line)


def parse_clang_record(path):
    passed = Counter()
    missed = Counter()
    analysis = Counter()
    kind = None
    if not path.is_file():
        return passed, missed, analysis
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("--- !Passed"):
            kind = "passed"
        elif line.startswith("--- !Missed"):
            kind = "missed"
        elif line.startswith("--- !Analysis"):
            kind = "analysis"
        elif line.startswith("Pass:") and kind is not None:
            pass_name = line.split(":", 1)[1].strip()
            if kind == "passed":
                passed[pass_name] += 1
            elif kind == "missed":
                missed[pass_name] += 1
            else:
                analysis[pass_name] += 1
            kind = None
    return passed, missed, analysis


def compiler_configuration(language, family, optimization):
    compiler = family
    if language == "cpp":
        compiler = {"gcc": "g++", "clang": "clang++"}[family]
    return compiler, [f"-std={'c++17' if language == 'cpp' else 'c11'}", optimization, "-fno-lto"]


def compile_and_measure(case, language, family, optimization):
    extension = "cpp" if language == "cpp" else "c"
    compiler, flags = compiler_configuration(language, family, optimization)
    build = case / "build" / f"{family}-{optimization[1:]}"
    build.mkdir(parents=True, exist_ok=True)
    record = build / ("opt-info.txt" if family == "gcc" else "opt-record.yaml")
    record_flags = (
        [f"-fopt-info-optimized-all={record}"] if family == "gcc"
        else ["-fsave-optimization-record", f"-foptimization-record-file={record}"]
    )
    function_object = build / "func.o"
    driver_object = build / "driver.o"
    executable = build / "test"
    status, _, stderr = invoke([
        compiler, *flags, *record_flags, "-c", case / f"func.{extension}", "-o", function_object,
    ])
    if status != 0:
        return {"valid": False, "error": f"function compilation: {stderr}"}
    status, _, stderr = invoke([
        compiler, *flags, "-c", case / f"driver.{extension}", "-o", driver_object,
    ])
    if status != 0:
        return {"valid": False, "error": f"driver compilation: {stderr}"}
    status, _, stderr = invoke([compiler, *flags, function_object, driver_object, "-o", executable])
    if status != 0:
        return {"valid": False, "error": f"link: {stderr}"}
    status, stdout, stderr = invoke([executable], timeout=15)
    if status != 0:
        return {"valid": False, "error": f"execution: {stderr}"}
    result = {"checksum": stdout.strip(), "valid": True}
    if family == "gcc":
        result["records"] = parse_gcc_record(record)
    else:
        passed, missed, analysis = parse_clang_record(record)
        result["records"] = sum(passed.values())
        result["passed_by_pass"] = dict(passed)
        result["missed_by_pass"] = dict(missed)
        result["analysis_by_pass"] = dict(analysis)
    return result


def process_job(args, policies, repetition, seed):
    label = "on" if policies else "off"
    case = args.output / "work" / f"rep-{repetition}-seed-{seed}-{label}"
    case.mkdir(parents=True)
    result = {"policies": label, "repetition": repetition, "seed": seed, "case_dir": str(case)}
    command = [
        args.generator,
        "--seed", seed,
        "--language", args.language,
        "--output", case,
        "--functions", args.functions,
        "--statements", args.statements,
        "--expr-depth", args.expr_depth,
        "--globals", args.globals,
    ]
    if not policies:
        command.append("--no-policies")
    status, _, stderr = invoke(command)
    if status != 0:
        result.update(valid=False, error=f"generation: {stderr}")
        return result
    manifest = json.loads((case / "manifest.json").read_text())
    result["expected_checksum"] = manifest["expected_checksum"]
    result["stats"] = manifest["stats"]
    extension = "cpp" if args.language == "cpp" else "c"
    source_bytes = (case / f"func.{extension}").read_bytes() + (case / f"driver.{extension}").read_bytes()
    result["source_sha256"] = hashlib.sha256(source_bytes).hexdigest()
    result["source_bytes"] = len(source_bytes)
    result["valid"] = True
    result["compilers"] = {}
    for family in ("gcc", "clang"):
        for optimization in ("-O2", "-O3"):
            key = f"{family}-{optimization[1:]}"
            measured = compile_and_measure(case, args.language, family, optimization)
            result["compilers"][key] = measured
            if not measured.get("valid", False):
                result["valid"] = False
            elif measured["checksum"] != manifest["expected_checksum"]:
                result["valid"] = False
                measured["valid"] = False
                measured["error"] = (
                    f"checksum {measured['checksum']} != {manifest['expected_checksum']}"
                )
    return result


def paired_statistics(on_results, off_results):
    paired = {}
    for result in on_results:
        if result.get("valid"):
            paired[(result["repetition"], result["seed"], "on")] = result
    for result in off_results:
        if result.get("valid"):
            paired[(result["repetition"], result["seed"], "off")] = result
    output = {}
    for key in ("gcc-O2", "gcc-O3", "clang-O2", "clang-O3"):
        differences = []
        for repetition, seed, _ in list(paired):
            if _ != "on":
                continue
            on = paired.get((repetition, seed, "on"))
            off = paired.get((repetition, seed, "off"))
            if on is None or off is None:
                continue
            on_count = on["compilers"][key]["records"]
            off_count = off["compilers"][key]["records"]
            differences.append(math.log((on_count + 0.5) / (off_count + 0.5)))
        entry = {"paired_cases": len(differences), "pseudocount": 0.5}
        if differences:
            mean = statistics.fmean(differences)
            entry["mean_log_ratio"] = mean
            entry["geometric_mean_ratio"] = math.exp(mean)
            if len(differences) > 1:
                standard_error = statistics.stdev(differences) / math.sqrt(len(differences))
                entry["approximate_95_percent_log_interval"] = [
                    mean - 1.96 * standard_error,
                    mean + 1.96 * standard_error,
                ]
        output[key] = entry
    return output


def aggregate(results):
    output = {
        "cases": len(results),
        "valid_cases": sum(1 for result in results if result.get("valid")),
        "invalid_cases": sum(1 for result in results if not result.get("valid")),
        "unique_checksums": len({result.get("expected_checksum") for result in results}),
        "unique_sources": len({result.get("source_sha256") for result in results}),
        "source_bytes": sum(result.get("source_bytes", 0) for result in results),
        "generation_stats": {},
        "optimization": {},
    }
    generation = defaultdict(int)
    optimization = defaultdict(lambda: {"records": 0, "passed_by_pass": Counter(),
                                        "missed_by_pass": Counter(), "analysis_by_pass": Counter()})
    for result in results:
        for key, value in result.get("stats", {}).items():
            generation[key] += value
        if not result.get("valid"):
            continue
        for compiler, measured in result.get("compilers", {}).items():
            if not measured.get("valid", False):
                continue
            target = optimization[compiler]
            target["records"] += measured["records"]
            for name in ("passed_by_pass", "missed_by_pass", "analysis_by_pass"):
                target[name].update(measured.get(name, {}))
    output["generation_stats"] = dict(sorted(generation.items()))
    for compiler, values in optimization.items():
        output["optimization"][compiler] = {
            "records": values["records"],
            "passed_by_pass": dict(sorted(values["passed_by_pass"].items())),
            "missed_by_pass": dict(sorted(values["missed_by_pass"].items())),
            "analysis_by_pass": dict(sorted(values["analysis_by_pass"].items())),
        }
    return output


def ratios(on, off):
    output = {}
    for compiler in sorted(set(on["optimization"]) | set(off["optimization"])):
        on_count = on["optimization"].get(compiler, {}).get("records", 0)
        off_count = off["optimization"].get(compiler, {}).get("records", 0)
        output[compiler] = {
            "on": on_count,
            "off": off_count,
            "ratio": on_count / off_count if off_count else None,
        }
    geometric = {}
    for compiler in ("clang-O2", "clang-O3"):
        ratios_by_pass = []
        on_passes = on["optimization"].get(compiler, {}).get("passed_by_pass", {})
        off_passes = off["optimization"].get(compiler, {}).get("passed_by_pass", {})
        for pass_name in sorted(set(on_passes) & set(off_passes)):
            if on_passes[pass_name] > 0 and off_passes[pass_name] > 0:
                ratios_by_pass.append(on_passes[pass_name] / off_passes[pass_name])
        geometric[compiler] = {
            "shared_nonzero_passes": len(ratios_by_pass),
            "geometric_mean_pass_ratio": (
                math.exp(statistics.fmean(math.log(value) for value in ratios_by_pass))
                if ratios_by_pass else None
            ),
        }
    return {"total_records": output, "clang_pass_geometric_means": geometric}


def markdown_report(summary):
    lines = [
        "# Generation-policy evaluation",
        "",
        "This is a matched-seed comparison using distro-packaged GCC and Clang on "
        "Linux/AArch64. Optimization records are not the paper's LLVM statistics "
        "counters and are reported as a separate fallback metric.",
        "",
        "## Validity and diversity",
        "",
        "| Policy | Cases | Valid | Invalid | Unique checksums | Unique sources | Source bytes |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    for label in ("on", "off"):
        data = summary["policies"][label]
        lines.append(
            f"| {label} | {data['cases']} | {data['valid_cases']} | {data['invalid_cases']} | "
            f"{data['unique_checksums']} | {data['unique_sources']} | {data['source_bytes']} |"
        )
    lines += [
        "",
        "## Optimization-record totals",
        "",
        "| Configuration | Policies on | Policies off | On/off ratio |",
        "|---|---:|---:|---:|",
    ]
    for compiler, data in summary["ratios"]["total_records"].items():
        ratio = data["ratio"]
        lines.append(
            f"| {compiler} | {data['on']} | {data['off']} | "
            f"{ratio:.4f} |" if ratio is not None else
            f"| {compiler} | {data['on']} | {data['off']} | n/a |"
        )
    lines += ["", "## Clang per-pass geometric means", ""]
    for compiler, data in summary["ratios"]["clang_pass_geometric_means"].items():
        value = data["geometric_mean_pass_ratio"]
        rendered = f"{value:.4f}" if value is not None else "n/a"
        lines.append(f"- `{compiler}`: {rendered} across {data['shared_nonzero_passes']} shared nonzero passes.")
    lines += [
        "",
        "## Paired exploratory comparison",
        "",
        "Log ratios use a 0.5 pseudocount to include zero-record pairs. Intervals "
        "are approximate normal intervals, not a reproduction of the paper's "
        "zero-mean test.",
        "",
    ]
    for compiler, data in summary["paired_statistics"].items():
        lines.append(
            f"- `{compiler}`: {data.get('paired_cases', 0)} pairs, geometric mean "
            f"{data.get('geometric_mean_ratio', 'n/a')}."
        )
    lines += [
        "",
        "## Limitations",
        "",
        "- Ubuntu Clang reports that statistics are disabled; no direct LLVM "
        "optimization-counter comparison was performed.",
        "- GCC `-fopt-info` and Clang optimization records expose emitted remarks, "
        "not every transformation performed by the compilers.",
        "- Compiler source coverage was not measured because instrumented compiler "
        "builds are outside the authorized scope.",
        "",
        f"Campaign wall time: {summary['campaign_seconds']} seconds; workers: "
        f"{summary['workers']}; language: {summary['language']}.",
        "",
    ]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generator", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--seeds", type=int, default=16)
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--start-seed", type=int, default=0)
    parser.add_argument("--workers", type=int, default=8)
    parser.add_argument("--language", choices=("c", "cpp"), default="c")
    parser.add_argument("--functions", type=int, default=2)
    parser.add_argument("--statements", type=int, default=16)
    parser.add_argument("--expr-depth", type=int, default=4)
    parser.add_argument("--globals", type=int, default=12)
    parser.add_argument("--keep-all", action="store_true")
    args = parser.parse_args()
    if not 1 <= args.workers <= 8:
        parser.error("--workers must be in 1..8")
    if args.seeds < 1 or args.repetitions < 1 or args.start_seed < 0:
        parser.error("seed/repetition counts must be positive and start seed nonnegative")
    args.generator = args.generator.resolve()
    args.output = args.output.resolve()
    if args.output.exists():
        parser.error(f"output path already exists: {args.output}")
    (args.output / "work").mkdir(parents=True)
    version_script = Path(__file__).resolve().parents[1] / "scripts" / "tool-versions.sh"
    versions = subprocess.run(
        ["bash", version_script], text=True, stdout=subprocess.PIPE, check=True
    )
    (args.output / "environment.txt").write_text(versions.stdout)
    jobs = [
        (policies, repetition, args.start_seed + repetition * args.seeds + offset)
        for repetition in range(args.repetitions)
        for offset in range(args.seeds)
        for policies in (True, False)
    ]
    results = []
    started = time.monotonic()
    with ThreadPoolExecutor(max_workers=args.workers) as executor:
        futures = [executor.submit(process_job, args, *job) for job in jobs]
        for completed, future in enumerate(as_completed(futures), 1):
            result = future.result()
            results.append(result)
            if result.get("valid") and not args.keep_all:
                shutil.rmtree(result["case_dir"], ignore_errors=True)
            print(
                f"[{completed}/{len(jobs)}] rep={result['repetition']} seed={result['seed']} "
                f"policies={result['policies']} valid={result.get('valid')}",
                flush=True,
            )
    results.sort(key=lambda result: (result["repetition"], result["seed"], result["policies"]))
    with (args.output / "results.jsonl").open("w") as output:
        for result in results:
            output.write(json.dumps(result) + "\n")
    on_results = [result for result in results if result["policies"] == "on"]
    off_results = [result for result in results if result["policies"] == "off"]
    on = aggregate(on_results)
    off = aggregate(off_results)
    summary = {
        "language": args.language,
        "workers": args.workers,
        "seeds_per_repetition": args.seeds,
        "repetitions": args.repetitions,
        "campaign_seconds": round(time.monotonic() - started, 3),
        "policies": {"on": on, "off": off},
        "ratios": ratios(on, off),
        "paired_statistics": paired_statistics(on_results, off_results),
        "limitations": [
            "Direct LLVM statistics are disabled in the packaged compiler.",
            "Optimization records are emitted remarks, not complete transformation counters.",
            "Compiler source coverage was not measured.",
        ],
    }
    (args.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    (args.output / "report.md").write_text(markdown_report(summary))
    print(json.dumps(summary["ratios"]["total_records"], indent=2))
    print(f"report: {args.output / 'report.md'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
