#!/usr/bin/env python3
"""UB-gated interestingness test for generated C/C++ compiler failures."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


UB_WARNING = re.compile(
    r"warning:.*(uninitialized|array.bounds|out.of.bounds|shift.count|"
    r"division by zero|overflow|use.after.free|null pointer)",
    re.IGNORECASE,
)


def invoke(command, timeout=60, env=None):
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


def standard_flag(language):
    return "-std=c++17" if language == "cpp" else "-std=c11"


def compile_link(config, candidate, spec, directory, prefix):
    language = spec["language"]
    compiler = config["compiler"]
    flags = [standard_flag(language), "-fno-lto", "-I", spec["header_dir"], *config["flags"]]
    candidate_object = directory / f"{prefix}-candidate.o"
    driver_object = directory / f"{prefix}-driver.o"
    executable = directory / f"{prefix}-test"
    for source, output in ((candidate, candidate_object), (Path(spec["driver"]), driver_object)):
        status, _, stderr = invoke([compiler, *flags, "-c", source, "-o", output])
        if status != 0:
            return None, f"compilation failed ({status}): {stderr}"
        if UB_WARNING.search(stderr):
            return None, f"UB-related compiler warning: {stderr}"
    status, _, stderr = invoke([compiler, *flags, candidate_object, driver_object, "-o", executable])
    if status != 0:
        return None, f"link failed ({status}): {stderr}"
    env = os.environ.copy()
    env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    status, stdout, stderr = invoke([executable], timeout=15, env=env)
    if status != 0:
        return None, f"execution failed ({status}): {stderr}"
    return stdout.strip(), ""


def sanitizer_check(candidate, spec, directory):
    config = {
        "compiler": "clang++" if spec["language"] == "cpp" else "clang",
        "flags": [
            "-O1",
            "-g",
            "-fsanitize=address,undefined",
            "-fno-sanitize-recover=all",
            "-Wall",
            "-Wextra",
        ],
    }
    _, error = compile_link(config, candidate, spec, directory, "sanitizer")
    if error:
        return error

    compiler = "g++" if spec["language"] == "cpp" else "gcc"
    status, _, stderr = invoke([
        compiler,
        standard_flag(spec["language"]),
        "-O1",
        "-fno-lto",
        "-I", spec["header_dir"],
        "-Wall",
        "-Wextra",
        "-Wuninitialized",
        "-Wmaybe-uninitialized",
        "-c", candidate,
        "-o", directory / "gcc-warning-candidate.o",
    ])
    if status != 0:
        return f"GCC warning-check compilation failed ({status}): {stderr}"
    if UB_WARNING.search(stderr):
        return f"UB-related GCC warning: {stderr}"
    return ""


def valgrind_check(candidate, spec, directory):
    config = {
        "compiler": "clang++" if spec["language"] == "cpp" else "clang",
        "flags": ["-O0", "-g", "-Wall", "-Wextra"],
    }
    _, error = compile_link(config, candidate, spec, directory, "valgrind")
    if error:
        return error
    executable = directory / "valgrind-test"
    status, stdout, stderr = invoke([
        "valgrind",
        "--error-exitcode=99",
        "--leak-check=full",
        "--errors-for-leak-kinds=definite",
        "--track-origins=yes",
        executable,
    ], timeout=60)
    if status != 0:
        return f"Valgrind rejected candidate ({status}): {stdout}{stderr}"
    return ""


def ice_interesting(candidate, spec, directory):
    target = spec["target"]
    candidate_object = directory / "ice-candidate.o"
    status, _, stderr = invoke([
        target["compiler"],
        standard_flag(spec["language"]),
        "-fno-lto",
        "-I", spec["header_dir"],
        *target["flags"],
        "-c", candidate,
        "-o", candidate_object,
    ])
    if status == 0:
        return False, "target compiler accepted the candidate"
    signature = spec.get("ice_signature", "")
    if signature and signature not in stderr:
        return False, "ICE signature changed"
    if status > 0 and not signature:
        return False, "ordinary compilation error is not an ICE"
    return True, "ICE reproduced"


def wrong_code_interesting(candidate, spec, directory):
    target_output, error = compile_link(spec["target"], candidate, spec, directory, "target")
    if error:
        return False, error
    reference_output, error = compile_link(spec["reference"], candidate, spec, directory, "reference")
    if error:
        return False, error
    expected = spec["expected"]
    if target_output != expected["target"] or reference_output != expected["reference"]:
        return False, (
            f"checksum signature changed: target={target_output!r} reference={reference_output!r}"
        )
    if target_output == reference_output:
        return False, "target and reference now agree"
    return True, "wrong-code signature reproduced"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--spec", required=True, type=Path)
    parser.add_argument("--verify", action="store_true", help="use the case file instead of C-Reduce cwd")
    args = parser.parse_args()
    spec_path = args.spec.resolve()
    spec = json.loads(spec_path.read_text())
    candidate = (Path(spec["case_dir"]) if args.verify else Path.cwd()) / spec["candidate_name"]
    if not candidate.is_file():
        print(f"candidate not found: {candidate}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="yarpgen-interesting-") as temporary:
        directory = Path(temporary)
        error = sanitizer_check(candidate, spec, directory)
        if error:
            print(f"rejected by sanitizer/warnings gate: {error}", file=sys.stderr)
            return 1
        if spec["kind"] == "ice":
            interesting, message = ice_interesting(candidate, spec, directory)
        else:
            interesting, message = wrong_code_interesting(candidate, spec, directory)
        if interesting:
            error = valgrind_check(candidate, spec, directory)
            if error:
                interesting = False
                message = error
    print(message)
    return 0 if interesting else 1


if __name__ == "__main__":
    sys.exit(main())
