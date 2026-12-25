#!/usr/bin/env python3
"""Summarize raw E01-E06 benchmark trials without hiding incomplete runs.

Usage: python3 tests/integration/summarize_benchmark.py PATH/benchmark.csv
Reports median and range across trials. Only fully completed trials contribute
to speedup; incomplete/failed trials are listed separately.
"""
import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path


def main(path):
    rows = list(csv.DictReader(Path(path).open(newline="", encoding="utf-8")))
    required = {"experiment", "workers", "workload", "run", "jobs", "completed",
                "failed", "incomplete", "makespan_s", "throughput_jobs_per_s",
                "completion_rate_pct"}
    if not rows or not required.issubset(rows[0]):
        raise ValueError(f"CSV must contain columns: {', '.join(sorted(required))}")

    groups = defaultdict(list)
    bad = []
    for row in rows:
        key = (row["experiment"], row["workload"], int(row["workers"]))
        if int(row["incomplete"]) == 0 and int(row["failed"]) == 0 and int(row["completed"]) == int(row["jobs"]):
            groups[key].append(row)
        else:
            bad.append(row)

    if bad:
        print("## Incomplete or failed trials (excluded from speedup)")
        print("| Experiment | Run | Workers | Completed | Failed | Incomplete | Completion rate |")
        print("|---|---:|---:|---:|---:|---:|---:|")
        for r in bad:
            print(f"| {r['experiment']} | {r['run']} | {r['workers']} | {r['completed']} | {r['failed']} | {r['incomplete']} | {r['completion_rate_pct']}% |")

    for workload in sorted({key[1] for key in groups}):
        baseline_rows = [r for (exp, w, n), values in groups.items()
                         if w == workload and n == 1 for r in values]
        baseline = statistics.median(float(r["makespan_s"]) for r in baseline_rows) if baseline_rows else None
        print(f"\n## Workload: {workload}\n")
        print("| Experiment | Workers | Median makespan (s) | Range (s) | Median throughput (jobs/s) | Median completion | Speedup | Efficiency | Trials |")
        print("|---|---:|---:|---:|---:|---:|---:|---:|---:|")
        for (exp, w, n), values in sorted(groups.items(), key=lambda item: (item[0][2], item[0][0])):
            if w != workload:
                continue
            times = [float(r["makespan_s"]) for r in values]
            throughputs = [float(r["throughput_jobs_per_s"]) for r in values]
            rates = [float(r["completion_rate_pct"]) for r in values]
            med = statistics.median(times)
            speedup = baseline / med if baseline else float("nan")
            print(f"| {exp} | {n} | {med:.3f} | {min(times):.3f}–{max(times):.3f} | "
                  f"{statistics.median(throughputs):.3f} | {statistics.median(rates):.1f}% | "
                  f"{speedup:.2f} | {speedup/n:.1%} | {len(values)} |")
    if not groups:
        raise SystemExit("No fully completed trials available for summary.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        raise SystemExit(2)
    main(sys.argv[1])
