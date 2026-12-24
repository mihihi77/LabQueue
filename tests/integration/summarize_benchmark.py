#!/usr/bin/env python3
"""Turn benchmark.csv (from it08_performance.sh) into the results tables of docs/benchmark-plan.md.

Speedup = makespan(1 worker) / makespan(n workers); efficiency = speedup / n.
Uses the median of the repeated runs.  Usage: summarize_benchmark.py benchmark.csv
"""
import csv
import statistics
import sys
from collections import defaultdict


def main(path):
    runs = defaultdict(list)
    for row in csv.DictReader(open(path)):
        if int(row["completed"]) == int(row["jobs"]):
            runs[(row["workload"], int(row["workers"]))].append(float(row["makespan_s"]))

    for workload in sorted({w for w, _ in runs}):
        base = statistics.median(runs[(workload, 1)]) if runs.get((workload, 1)) else None
        print(f"\nWorkload: {workload}\n")
        print("| Workers | Makespan (s) | Throughput (jobs/s) | Speedup | Efficiency | Runs |")
        print("|---|---|---|---|---|---|")
        for (w, n), values in sorted(runs.items()):
            if w != workload:
                continue
            makespan = statistics.median(values)
            jobs = 12
            speedup = base / makespan if base else float("nan")
            print(f"| {n} | {makespan:.2f} | {jobs / makespan:.3f} | {speedup:.2f} | {speedup / n:.0%} | {len(values)} |")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
