#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Compare repeated native benchmark runs of several builds against the first.

Each label directory holds timing-<n>.csv files from compare.sh and one
allocations.csv. A run's statistic for an operation is the median of its 31
batch averages. Across runs the table reports the median, minimum and
maximum of those run medians and the pooled nearest-rank p95. A build is
compared with the baseline round by round, because compare.sh runs every
build once per round: a difference is reported outside noise only when
every round agrees on its direction by more than the threshold.
"""
import argparse
import csv
import statistics
from collections import defaultdict
from pathlib import Path

THRESHOLD = 0.03


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_label(root, label):
    runs = sorted(root.joinpath(label).glob("timing-*.csv"),
                  key=lambda p: int(p.stem.split("-")[1]))
    require(runs, f"No timing files for {label}")
    per_run = defaultdict(dict)
    pooled = defaultdict(list)
    sizes = {}
    for path in runs:
        number = int(path.stem.split("-")[1])
        batches = defaultdict(list)
        with path.open(encoding="utf-8", newline="") as f:
            for row in csv.DictReader(f):
                key = row["case"], row["operation"]
                value = int(row["batch_ns"]) / int(row["iterations"])
                batches[key].append(value)
                sizes[row["case"]] = int(row["bytes"])
        for key, values in batches.items():
            require(len(values) == 31, f"Incomplete batches {label} {path.name} {key}")
            per_run[key][number] = statistics.median(values)
            pooled[key].extend(values)
    heap = {}
    with root.joinpath(label, "allocations.csv").open(encoding="utf-8", newline="") as f:
        for row in csv.DictReader(f):
            heap[row["case"], row["operation"]] = (int(row["new_calls"]),
                                                   int(row["peak_requested_bytes"]))
    return per_run, pooled, heap, sizes


def p95(values):
    values = sorted(values)
    return values[(95 * len(values) + 99) // 100 - 1]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("results", type=Path)
    cli.add_argument("labels", nargs="+", help="build labels, the first is the baseline")
    opts = cli.parse_args()
    data = {label: read_label(opts.results, label) for label in opts.labels}
    base = opts.labels[0]
    order = list(data[base][0])
    for label in opts.labels[1:]:
        order += [key for key in data[label][0] if key not in order]
    rows: list[list[object]] = [
        ["case", "operation", "label", "runs", "median_us", "min_us", "max_us", "p95_us",
         "ratio", "round_min", "round_max", "verdict", "new_calls", "peak_bytes"]]
    lines = [f"# Native Bencode comparison against {base}", "",
             "Microseconds per operation. Median, minimum and maximum of the run medians; "
             "p95 over all batch averages. Ratios divide by the baseline, per round and overall. "
             f"A verdict leaves noise only when every round differs by more than "
             f"{THRESHOLD:.0%} in the same direction.", "",
             "| Input | Operation | Build | Median | Min | Max | p95 | Ratio | Rounds | Verdict "
             "| New calls | Peak B |",
             "|---|---|---|---:|---:|---:|---:|---:|---|---|---:|---:|"]
    for key in order:
        for label in opts.labels:
            per_run, pooled, heap, _ = data[label]
            if key not in per_run:
                continue
            medians = per_run[key]
            values = list(medians.values())
            med = statistics.median(values)
            ratio = rounds = low_text = high_text = verdict = ""
            base_runs = data[base][0].get(key)
            if label != base and base_runs:
                common = sorted(set(medians) & set(base_runs))
                paired = [medians[r] / base_runs[r] for r in common]
                ratio = med / statistics.median(base_runs.values())
                low, high = min(paired), max(paired)
                if low > 1 + THRESHOLD:
                    verdict = "slower"
                elif high < 1 - THRESHOLD:
                    verdict = "faster"
                else:
                    verdict = "noise"
                low_text, high_text = f"{low:.3f}", f"{high:.3f}"
                rounds = f"{low_text}..{high_text}"
                ratio = f"{ratio:.3f}"
            elif label != base:
                verdict = "new"
            calls, peak = heap.get(key, ("", ""))
            if label != base and key in data[base][2] and (calls, peak) != data[base][2][key]:
                verdict += " heap"
            rows.append([*key, label, len(values), f"{med / 1000:.3f}", f"{min(values) / 1000:.3f}",
                         f"{max(values) / 1000:.3f}", f"{p95(pooled[key]) / 1000:.3f}", ratio,
                         low_text, high_text, verdict.strip(), calls, peak])
            lines.append(f"| {key[0]} | `{key[1]}` | {label} | {med / 1000:.3f} | "
                         f"{min(values) / 1000:.3f} | {max(values) / 1000:.3f} | "
                         f"{p95(pooled[key]) / 1000:.3f} | {ratio} | {rounds} | "
                         f"{verdict.strip()} | {calls} | {peak} |")
    with opts.results.joinpath("comparison.csv").open("w", encoding="utf-8", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(rows)
    opts.results.joinpath("comparison.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))


if __name__ == "__main__":
    main()
