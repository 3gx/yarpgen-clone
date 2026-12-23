#!/usr/bin/env python3
"""Bounded parallel differential compiler testing for generated programs."""

import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import time


ICE_PATTERN = re.compile(
    r"internal compiler error|stack dump|please submit a bug|assertion|unreachable executed|"
    r"segmentation fault|illegal instruction",
    re.IGNORECASE,
)


def invoke(command, timeout, env=None):
    try:
        result = subprocess.run(
            [str(part) for part in command],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
            check=False,
            env=env,
        )
        return result.returncode, result.stdout, result.stderr
    except subprocess.TimeoutExpired:
        return 124, "", "timeout"
    except FileNotFoundError as error:
        return 127, "", str(error)


def standard_flag(language):
    return "-std=c++17" if language == "cpp" else "-std=c11"


def matrix(language):
    configurations = []
    for family, compiler in (("gcc", "gcc"), ("clang", "clang")):
        if language == "cpp":
            compiler = {"gcc": "g++", "clang": "clang++"}[compiler]
        for name, flags in (
            ("O0", ["-O0"]),
            ("O2", ["-O2"]),
            ("O3", ["-O3"]),
            ("O3-native", ["-O3", "-mcpu=native"]),
        ):
            configurations.append({
                "name": f"{family}-{name}",
                "compiler": compiler,
                "flags": flags,
                "sanitizer": False,
            })
    configurations.append({
        "name": "clang-O1-sanitize",
        "compiler": "clang++" if language == "cpp" else "clang",
        "flags": ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"],
        "sanitizer": True,
    })
    return configurations


def compiler_version(compiler):
    status, stdout, stderr = invoke([compiler, "--version"], 10)
    return (stdout or stderr).splitlines()[0] if status == 0 else "unavailable"


def is_ice(status, stderr):
    return status < 0 or (status != 124 and bool(ICE_PATTERN.search(stderr)))


def ice_signature(stderr):
    for line in stderr.splitlines():
        if ICE_PATTERN.search(line):
            return line[:500]
    return ""


def execute_config(case_dir, config, language, build_name, compile_timeout, run_timeout):
    extension = "cpp" if language == "cpp" else "c"
    build_dir = case_dir / "build" / build_name
    build_dir.mkdir(parents=True, exist_ok=True)
    log_dir = case_dir / "logs"
    log_dir.mkdir(exist_ok=True)
    flags = [standard_flag(language), "-fno-lto", *config["flags"]]
    objects = []
    compile_log = ""
    for stem in ("driver", "func"):
        source = case_dir / f"{stem}.{extension}"
        output = build_dir / f"{stem}.o"
        status, stdout, stderr = invoke(
            [config["compiler"], *flags, "-c", source, "-o", output], compile_timeout
        )
        compile_log += f"$ {config['compiler']} {' '.join(flags)} -c {source}\n{stdout}{stderr}\n"
        if status != 0:
            (log_dir / f"{build_name}.compile.log").write_text(compile_log)
            return {
                "ok": False,
                "kind": "ice_candidate" if is_ice(status, stderr) else "compile_error",
                "status": status,
                "stderr": stderr,
                "config": config,
            }
        objects.append(output)
    executable = build_dir / "test"
    status, stdout, stderr = invoke(
        [config["compiler"], *flags, *objects, "-o", executable], compile_timeout
    )
    compile_log += f"$ link\n{stdout}{stderr}\n"
    (log_dir / f"{build_name}.compile.log").write_text(compile_log)
    if status != 0:
        return {
            "ok": False,
            "kind": "ice_candidate" if is_ice(status, stderr) else "link_error",
            "status": status,
            "stderr": stderr,
            "config": config,
        }
    env = os.environ.copy()
    env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    status, stdout, stderr = invoke([executable], run_timeout, env=env)
    (log_dir / f"{build_name}.run.log").write_text(f"status={status}\n{stdout}{stderr}")
    if status != 0:
        return {
            "ok": False,
            "kind": "sanitizer_failure" if config["sanitizer"] else "runtime_error",
            "status": status,
            "stderr": stderr,
            "config": config,
        }
    return {
        "ok": True,
        "checksum": stdout.strip(),
        "executable": executable,
        "config": config,
    }


def write_reduction_artifacts(case_dir, language, kind, target, reference=None, expected=None):
    extension = "cpp" if language == "cpp" else "c"
    spec = {
        "version": 1,
        "kind": kind,
        "language": language,
        "case_dir": str(case_dir),
        "candidate_name": f"func.{extension}",
        "driver": str(case_dir / f"driver.{extension}"),
        "header_dir": str(case_dir),
        "target": {"compiler": target["compiler"], "flags": target["flags"]},
    }
    if kind == "ice":
        spec["ice_signature"] = ice_signature(target.get("stderr", ""))
    else:
        spec["reference"] = {"compiler": reference["compiler"], "flags": reference["flags"]}
        spec["expected"] = expected
    spec_path = case_dir / "reduction.json"
    spec_path.write_text(json.dumps(spec, indent=2) + "\n")
    helper = Path(__file__).resolve().parent / "interestingness.py"
    interestingness = case_dir / "interestingness.sh"
    interestingness.write_text(
        "#!/bin/sh\nexec python3 " + shlex.quote(str(helper)) + " --spec " +
        shlex.quote(str(spec_path)) + '\n'
    )
    interestingness.chmod(0o755)
    reproduce = case_dir / "reproduce.sh"
    reproduce.write_text(
        "#!/bin/sh\nexec python3 " + shlex.quote(str(helper)) + " --spec " +
        shlex.quote(str(spec_path)) + " --verify\n"
    )
    reproduce.chmod(0o755)
    reduce = case_dir / "reduce.sh"
    candidate = f"func.{extension}"
    reduce.write_text(
        "#!/bin/sh\nset -eu\n"
        f"if [ ! -f func.original.{extension} ]; then cp {candidate} func.original.{extension}; fi\n"
        "creduce --n 4 ./interestingness.sh " + candidate + "\n" +
        "python3 " + shlex.quote(str(helper)) + " --spec " + shlex.quote(str(spec_path)) +
        " --verify\n"
    )
    reduce.chmod(0o755)
    return spec_path


def failure_fingerprint(result):
    status = result.get("status")
    if status == "ice_candidate":
        signature = result.get("error", "")
        match = ICE_PATTERN.search(signature)
        normalized = match.group(0).lower() if match else "signal"
        return f"ice|{normalized}"
    if status == "wrong_code_candidate":
        expected = result.get("expected_checksum")
        mismatching = sorted(
            name for name, checksum in result.get("checksums", {}).items() if checksum != expected
        )
        return "wrong-code|" + ",".join(mismatching)
    return None


def process_case(args, seed, language, case_dir):
    started = time.monotonic()
    case_dir.mkdir(parents=True)
    result = {
        "seed": seed,
        "language": language,
        "case_dir": str(case_dir),
        "status": "infrastructure_error",
    }
    command = [
        args.generator,
        "--seed", seed,
        "--language", language,
        "--output", case_dir,
        "--functions", args.functions,
        "--statements", args.statements,
        "--expr-depth", args.expr_depth,
        "--max-nesting", args.max_nesting,
        "--globals", args.globals,
    ]
    if args.no_policies:
        command.append("--no-policies")
    status, stdout, stderr = invoke(command, args.compile_timeout)
    (case_dir / "generation.log").write_text(f"status={status}\n{stdout}{stderr}")
    if status != 0:
        result["status"] = "generator_error"
        result["error"] = stderr
        return result
    try:
        manifest = json.loads((case_dir / "manifest.json").read_text())
    except (OSError, json.JSONDecodeError) as error:
        result["status"] = "generator_error"
        result["error"] = str(error)
        return result
    result["stats"] = manifest.get("stats", {})
    result["expected_checksum"] = manifest["expected_checksum"]
    configurations = matrix(language)
    sanitizer = next(config for config in configurations if config["sanitizer"])
    sanitized = execute_config(
        case_dir, sanitizer, language, sanitizer["name"], args.compile_timeout, args.run_timeout
    )
    if not sanitized["ok"]:
        result["status"] = sanitized["kind"]
        result["error"] = sanitized.get("stderr", "")
        return result

    outcomes = {}
    for config in configurations:
        if config["sanitizer"]:
            continue
        outcome = execute_config(
            case_dir, config, language, config["name"], args.compile_timeout, args.run_timeout
        )
        if not outcome["ok"]:
            if outcome["kind"] == "ice_candidate":
                retry = execute_config(
                    case_dir, config, language, config["name"] + "-retry",
                    args.compile_timeout, args.run_timeout,
                )
                if retry["ok"] or retry["kind"] != "ice_candidate":
                    result["status"] = "nondeterministic_failure"
                    return result
                target = dict(config)
                target["stderr"] = outcome.get("stderr", "")
                spec = write_reduction_artifacts(case_dir, language, "ice", target)
                result["reduction_spec"] = str(spec)
            result["status"] = outcome["kind"]
            result["error"] = outcome.get("stderr", "")
            return result
        outcomes[config["name"]] = outcome

    checksums = {name: outcome["checksum"] for name, outcome in outcomes.items()}
    result["checksums"] = checksums
    expected_checksum = manifest["expected_checksum"]
    if all(checksum == expected_checksum for checksum in checksums.values()):
        result["status"] = "success"
    elif len(set(checksums.values())) == 1 or expected_checksum not in checksums.values():
        result["status"] = "generator_mismatch"
    else:
        target_name = next(name for name, checksum in checksums.items() if checksum != expected_checksum)
        reference_name = next(name for name, checksum in checksums.items() if checksum == expected_checksum)
        target = outcomes[target_name]
        reference = outcomes[reference_name]
        stable = True
        for outcome in (target, reference):
            status, stdout, _ = invoke([outcome["executable"]], args.run_timeout)
            if status != 0 or stdout.strip() != outcome["checksum"]:
                stable = False
        if not stable:
            result["status"] = "nondeterministic_failure"
        else:
            result["status"] = "wrong_code_candidate"
            spec = write_reduction_artifacts(
                case_dir,
                language,
                "wrong_code",
                target["config"],
                reference["config"],
                {"target": target["checksum"], "reference": reference["checksum"]},
            )
            result["reduction_spec"] = str(spec)
    result["duration_seconds"] = round(time.monotonic() - started, 6)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generator", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--tests", type=int, default=100, help="seed count per selected language")
    parser.add_argument("--start-seed", type=int, default=0)
    parser.add_argument("--workers", type=int, default=4)
    parser.add_argument("--language", choices=("both", "c", "cpp"), default="both")
    parser.add_argument("--functions", type=int, default=2)
    parser.add_argument("--statements", type=int, default=16)
    parser.add_argument("--expr-depth", type=int, default=4)
    parser.add_argument("--max-nesting", type=int, default=2)
    parser.add_argument("--globals", type=int, default=12)
    parser.add_argument("--compile-timeout", type=int, default=60)
    parser.add_argument("--run-timeout", type=int, default=15)
    parser.add_argument("--no-policies", action="store_true")
    parser.add_argument("--keep-all", action="store_true")
    args = parser.parse_args()
    if not 1 <= args.workers <= 8:
        parser.error("--workers must be in 1..8")
    if args.tests < 1 or args.start_seed < 0:
        parser.error("--tests must be positive and --start-seed nonnegative")
    args.generator = args.generator.resolve()
    args.output = args.output.resolve()
    if args.output.exists():
        parser.error(f"output path already exists: {args.output}")
    args.output.mkdir(parents=True)
    case_root = args.output / "cases"
    case_root.mkdir()
    languages = ("c", "cpp") if args.language == "both" else (args.language,)
    jobs = [
        (seed, language, case_root / f"seed-{seed}-{language}")
        for seed in range(args.start_seed, args.start_seed + args.tests)
        for language in languages
    ]
    (args.output / "configuration.json").write_text(json.dumps({
        "arguments": vars(args) | {"generator": str(args.generator), "output": str(args.output)},
        "compiler_versions": {
            name: compiler_version(name) for name in ("gcc", "g++", "clang", "clang++")
        },
        "worker_limit": 8,
        "build_job_limit": 4,
    }, indent=2, default=str) + "\n")

    statuses = Counter()
    aggregate_stats = defaultdict(int)
    candidate_clusters = defaultdict(list)
    started = time.monotonic()
    with (args.output / "results.jsonl").open("w") as result_file:
        with ThreadPoolExecutor(max_workers=args.workers) as executor:
            futures = {
                executor.submit(process_case, args, seed, language, case_dir): (seed, language)
                for seed, language, case_dir in jobs
            }
            for completed, future in enumerate(as_completed(futures), 1):
                seed, language = futures[future]
                try:
                    result = future.result()
                except Exception as error:  # Preserve unexpected worker failures as artifacts.
                    result = {
                        "seed": seed,
                        "language": language,
                        "status": "infrastructure_error",
                        "error": repr(error),
                        "case_dir": str(case_root / f"seed-{seed}-{language}"),
                    }
                statuses[result["status"]] += 1
                fingerprint = failure_fingerprint(result)
                if fingerprint is not None:
                    candidate_clusters[fingerprint].append({
                        "seed": seed,
                        "language": language,
                        "case_dir": result["case_dir"],
                    })
                    result["failure_fingerprint"] = fingerprint
                for key, value in result.pop("stats", {}).items():
                    aggregate_stats[key] += value
                if result["status"] == "success" and not args.keep_all:
                    shutil.rmtree(result["case_dir"], ignore_errors=True)
                result_file.write(json.dumps(result) + "\n")
                result_file.flush()
                print(
                    f"[{completed}/{len(jobs)}] seed={seed} {language}: {result['status']}",
                    flush=True,
                )
    summary = {
        "total_cases": len(jobs),
        "status_counts": dict(statuses),
        "aggregate_generation_stats": dict(sorted(aggregate_stats.items())),
        "campaign_seconds": round(time.monotonic() - started, 3),
        "workers": args.workers,
        "tests_per_language": args.tests,
        "languages": languages,
        "start_seed": args.start_seed,
        "generation_policies": not args.no_policies,
        "unique_candidate_failures": len(candidate_clusters),
        "candidate_clusters": dict(sorted(candidate_clusters.items())),
    }
    (args.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary["status_counts"], sort_keys=True))
    print(f"summary: {args.output / 'summary.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
