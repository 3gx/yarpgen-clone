#!/usr/bin/env python3
"""Compile, run, sanitize, and differentially check generated tests."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys


def run(command, *, cwd=None, timeout=60):
    return subprocess.run(
        [str(part) for part in command],
        cwd=cwd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
        check=False,
    )


def compile_test(source_dir, build_dir, compiler, language, optimization, sanitizers=False,
                 valgrind=False):
    build_dir.mkdir(parents=True, exist_ok=True)
    extension = "cpp" if language == "cpp" else "c"
    standard = "c++17" if language == "cpp" else "c11"
    driver = source_dir / f"driver.{extension}"
    function = source_dir / f"func.{extension}"
    driver_object = build_dir / "driver.o"
    function_object = build_dir / "func.o"
    executable = build_dir / "test"
    flags = [f"-std={standard}", optimization, "-fno-lto", "-g"]
    if sanitizers:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    for source, object_path in ((driver, driver_object), (function, function_object)):
        result = run([compiler, *flags, "-c", source, "-o", object_path])
        if result.returncode != 0:
            return None, f"compilation failed: {compiler} {flags}\n{result.stderr}"
    result = run([compiler, *flags, driver_object, function_object, "-o", executable])
    if result.returncode != 0:
        return None, f"link failed: {compiler} {flags}\n{result.stderr}"
    command = [executable]
    if valgrind:
        command = [
            "valgrind", "--error-exitcode=99", "--leak-check=full",
            "--errors-for-leak-kinds=definite", "--track-origins=yes", executable,
        ]
    result = run(command, timeout=60 if valgrind else 15)
    if result.returncode != 0:
        return None, (
            f"execution failed: {compiler} {flags}, status {result.returncode}\n"
            f"stdout: {result.stdout}\nstderr: {result.stderr}"
        )
    return result.stdout.strip(), ""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--generator", required=True, type=Path)
    parser.add_argument("--work-dir", required=True, type=Path)
    parser.add_argument("--seeds", type=int, default=2)
    parser.add_argument("--valgrind", action="store_true", help="also run each program under Valgrind")
    args = parser.parse_args()
    generator = args.generator.resolve()
    root = args.work_dir.resolve()
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)

    failures = []
    checks = 0
    for seed in range(args.seeds):
        for language in ("c", "cpp"):
            source_dir = root / f"seed-{seed}-{language}"
            result = run([
                generator,
                "--seed", seed,
                "--language", language,
                "--output", source_dir,
                "--functions", 2,
                "--statements", 12,
                "--globals", 12,
            ])
            if result.returncode != 0:
                failures.append(f"generation failed for {seed}/{language}: {result.stderr}")
                continue
            manifest = json.loads((source_dir / "manifest.json").read_text())
            expected = manifest["expected_checksum"]
            extension = "cpp" if language == "cpp" else "c"
            repeat_dir = root / f"seed-{seed}-{language}-repeat"
            result = run([
                generator, "--seed", seed, "--language", language,
                "--output", repeat_dir, "--functions", 2, "--statements", 12, "--globals", 12,
            ])
            for name in (f"func.{extension}", f"driver.{extension}", "test.h", "manifest.json"):
                if (source_dir / name).read_bytes() != (repeat_dir / name).read_bytes():
                    failures.append(f"nondeterministic output for {seed}/{language}: {name}")

            outputs = {}
            configurations = []
            for compiler in ("gcc", "clang"):
                for optimization in ("-O0", "-O2", "-O3"):
                    configurations.append((compiler, optimization, False, False))
            configurations.append(("clang", "-O1", True, False))
            if args.valgrind:
                configurations.append(("clang", "-O0", False, True))
            for compiler, optimization, sanitizers, valgrind in configurations:
                actual_compiler = ({"gcc": "g++", "clang": "clang++"}[compiler]
                                   if language == "cpp" else compiler)
                name = (f"{compiler}-{optimization[1:]}" + ("-sanitize" if sanitizers else "") +
                        ("-valgrind" if valgrind else ""))
                checksum, error = compile_test(
                    source_dir,
                    root / f"build-{seed}-{language}-{name}",
                    actual_compiler,
                    language,
                    optimization,
                    sanitizers,
                    valgrind,
                )
                checks += 1
                if error:
                    failures.append(f"{seed}/{language}/{name}: {error}")
                    continue
                if checksum != expected:
                    failures.append(
                        f"{seed}/{language}/{name}: checksum {checksum}, expected {expected}"
                    )
                outputs[(compiler, optimization)] = checksum
            if len(set(outputs.values())) > 1:
                failures.append(f"{seed}/{language}: differential outputs disagree: {outputs}")

    print(f"completed {checks} compile/run checks across {args.seeds} seeds and two languages")
    if failures:
        print("\n\n".join(failures), file=sys.stderr)
        print(f"{len(failures)} integration failure(s); artifacts: {root}", file=sys.stderr)
        return 1
    shutil.rmtree(root)
    print("generated programs are deterministic, sanitizer-clean, and differentially consistent")
    return 0


if __name__ == "__main__":
    sys.exit(main())
