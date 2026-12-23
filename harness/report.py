#!/usr/bin/env python3
"""Turn campaign and counter results into a markdown metrics report.

  python3 harness/report.py --campaign out/campaign --counters out/counters -o reports/metrics.md

Run inside the container so the compiler versions are the ones measured.
Standard library only.
"""
import argparse
import json
import os
import subprocess


def table(headers, rows):
    out = ["| " + " | ".join(headers) + " |", "|" + "|".join("---" for _ in headers) + "|"]
    for r in rows:
        out.append("| " + " | ".join(str(x) for x in r) + " |")
    return "\n".join(out) + "\n"


def version(cmd):
    try:
        return subprocess.run([cmd, "--version"], capture_output=True).stdout.decode().splitlines()[0]
    except Exception:
        return "unavailable"


def pct(x, digits=1):
    return "%.*f%%" % (digits, 100 * x)


def campaign_section(path, title):
    with open(os.path.join(path, "summary.json")) as f:
        s = json.load(f)
    md = ["## %s\n" % title]
    md.append(table(["Tests", "Wall time", "Tests per hour", "CPU time", "Peak memory of one job"],
                    [[s["tests"], "%.0f s" % s["wall_seconds"], s["tests_per_hour"],
                      "%.0f s" % s["cpu_seconds"], "%d MB" % s["peak_child_rss_mb"]]]))
    md.append("Outcomes:\n")
    md.append(table(["Outcome", "Tests"], sorted(s["outcomes"].items())))
    statuses = sorted({st for v in s["status_by_configuration"].values() for st in v})
    md.append("Status per configuration:\n")
    md.append(table(["Configuration"] + statuses,
                    [[name] + [v.get(st, 0) for st in statuses]
                     for name, v in s["status_by_configuration"].items()]))
    u = s["ub_freedom"]
    md.append("### Freedom from undefined behaviour\n")
    md.append(table(["Tests clean under UBSan+ASan (GCC and Clang) and matching the prediction",
                     "Generator bugs", "95% upper bound on the UB rate"],
                    [[u["tests_clean_under_sanitizers_and_matching_prediction"], u["generator_bugs"],
                      "%.4f%%" % (100 * u["upper_bound_95"]) if u["upper_bound_95"] else "n/a"]]))
    c = s["cpu_share"]
    md.append("### Where CPU time goes\n")
    rows = [["generator", "generation", pct(c["generation"], 2)]]
    for name in c["compile"]:
        rows.append([name, "compilation", pct(c["compile"][name], 2)])
        rows.append([name, "execution", pct(c["run"][name], 3)])
    md.append(table(["Tool", "Step", "Share of CPU time"], rows))
    a, b = s.get("diversity_with_policies"), s.get("diversity_without_policies")
    if a and b:
        md.append("### Diversity of the generated code\n")
        keys = [("tests", "Tests"), ("mean_statements", "Statements per test"),
                ("mean_expr_nodes", "Expression nodes per test"),
                ("operator_entropy_overall_bits", "Operator entropy, all tests pooled (bits)"),
                ("operator_entropy_per_test_bits", "Operator entropy within one test (bits)"),
                ("operator_share_spread_across_tests", "Spread of operator shares across tests"),
                ("rewrites_per_1000_operators", "UB rewrites per 1000 operators"),
                ("contexts_per_test", "Operator contexts per test"),
                ("reused_subexpressions_per_test", "Reused subexpressions per test"),
                ("reused_constants_share", "Share of constants that are reused")]
        md.append(table(["Metric", "With policies", "Without policies"],
                        [[label, a[k], b[k]] for k, label in keys]))
        ops = sorted(a["operator_share"], key=lambda k: -a["operator_share"][k])
        md.append("Operator mix (share of all operators):\n")
        md.append(table(["Operator", "With policies", "Without policies"],
                        [[k, pct(a["operator_share"][k]), pct(b["operator_share"].get(k, 0))] for k in ops]))
        md.append("Operators rewritten to avoid undefined behaviour (with policies): " +
                  ", ".join("%s %d" % kv for kv in sorted(a["rewrites_by_operator"].items(),
                                                          key=lambda kv: -kv[1])) + "\n")
    return "\n".join(md)


def counters_section(path):
    md = ["## Effect of generation policies on optimization counters\n"]
    rows, details = [], []
    for compiler in ("gcc", "clang"):
        p = os.path.join(path, "%s-report.json" % compiler)
        if not os.path.exists(p):
            continue
        with open(p) as f:
            r = json.load(f)
        rows.append([compiler, r["repetitions_per_mode"], "%g s" % r["seconds_per_repetition"],
                     r["tests_with_policies"], r["tests_without_policies"], r["counters"],
                     r["policies_better"], r["policies_worse"], r["comparable"],
                     r["geometric_mean_ratio"], r.get("geometric_mean_ratio_per_test")])
        ranked = sorted((x for x in r["rows"] if x["ratio"]), key=lambda x: -x["ratio"])
        only = [x["counter"] for x in r["rows"] if x["mean_without_policies"] == 0]
        details.append("### %s: largest gains and losses\n" % compiler)
        details.append(table(["Counter", "Mean with policies", "Mean without", "Ratio", "Verdict at 95%"],
                             [[x["counter"], x["mean_with_policies"], x["mean_without_policies"],
                               x["ratio"], x["verdict"]] for x in ranked[:10] + ranked[-10:]]))
        if only:
            details.append("Triggered only with policies: " + ", ".join(only[:20]) + "\n")
    md.append(table(["Compiler", "Repetitions per mode", "Length", "Tests with policies",
                     "Tests without", "Counters", "Policies better", "Policies worse",
                     "Comparable", "Geometric mean of ratios (equal time)",
                     "Geometric mean of ratios (per test)"], rows))
    return "\n".join(md + details)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--campaign", action="append", default=[], help="campaign directory (repeatable)")
    ap.add_argument("--counters")
    ap.add_argument("--coverage", help="directory written by harness/coverage.py")
    ap.add_argument("-o", "--output", required=True)
    opts = ap.parse_args()
    md = ["# Metrics\n", "Generated by `harness/report.py`. Do not edit by hand.\n",
          "- GCC: `%s`" % version("gcc-17"), "- Clang: `%s`\n" % version("clang-24")]
    for path in opts.campaign:
        if os.path.exists(os.path.join(path, "summary.json")):
            md.append(campaign_section(path, "Campaign `%s`" % path))
    if opts.counters:
        md.append(counters_section(opts.counters))
    if opts.coverage and os.path.exists(os.path.join(opts.coverage, "coverage.md")):
        with open(os.path.join(opts.coverage, "coverage.md")) as f:
            md.append(f.read())
    os.makedirs(os.path.dirname(os.path.abspath(opts.output)), exist_ok=True)
    with open(opts.output, "w") as f:
        f.write("\n".join(md))
    print("wrote %s" % opts.output)


if __name__ == "__main__":
    main()
