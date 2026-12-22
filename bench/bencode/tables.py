#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Validate complete sample batches and render the native Bencode tables."""
import argparse
import csv
from collections import defaultdict
from pathlib import Path

LEGACY = {
    "Read the wire": ["view", "lt_view", "view_fixed", "events", "events_64", "cursor"],
    "Borrow one encoded field": ["find_view", "view_and_find"],
    "Build typed records": ["parse_into", "parser_for_64", "cursor_typed", "codecs_decode",
                            "view_and_project"],
    "Project an existing index": ["project_only"],
    "Write from typed records": ["serialize", "codecs_encode", "serializer_64"],
}
GROUPS = {
    "Read the wire": ["view", "view_estimated", "lt_view", "view_fixed", "events",
                      "events_64", "cursor"],
    "Borrow one encoded field": ["find_view", "view_and_find"],
    "Build typed records": ["decode_into", "decode_into_reuse", "parser_for_64", "cursor_typed",
                            "codecs_decode", "view_and_project"],
    "Project an existing index": ["project_only"],
    "Write from typed records": ["encoder_direct", "encode_string", "codecs_encode",
                                  "serializer_1", "serializer_64", "serializer_4096", "round_trip"],
}
CASES = {"small": 300, "binary": 4, "records": 3}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_csv(path, fields):
    with path.open(encoding="utf-8", newline="") as f:
        reader = csv.DictReader(f)
        require(reader.fieldnames == fields.split(), f"Unexpected columns in {path}")
        for row in reader:
            require(None not in row, f"Extra column in {path}")
            key = row.pop("case"), row.pop("operation")
            yield key, {k: int(v) for k, v in row.items() if v or k != "retained_bytes"}


def render(root):
    samples = defaultdict(dict)
    sizes, memory = {}, {}
    extra = [root / f"timing-{n}.csv" for n in range(2, 6)]
    inputs = [root / "timing.csv"]
    if list(root.glob("timing-*.csv")):
        require(set(root.glob("timing-*.csv")) == set(extra), "Expected five complete runs")
        inputs.extend(extra)
    total = len(inputs) * 31
    fields = "case operation bytes sample iterations batch_ns"
    for i, path in enumerate(inputs):
        for key, r in read_csv(path, fields):
            require(1 <= r["sample"] <= 31, f"Invalid sample number {key}")
            n = i * 31 + r["sample"]
            case, _ = key
            require(n not in samples[key], f"Duplicate trial {key} {n}")
            require(case in CASES and r["iterations"] == CASES[case], f"Invalid repetitions {key}")
            require(r["batch_ns"] > 0 and r["bytes"] > 0, f"Invalid measurement {key}")
            require(sizes.setdefault(case, r["bytes"]) == r["bytes"], f"Different inputs {key}")
            samples[key][n] = r["batch_ns"] / r["iterations"]
    current = ("small", "view_estimated") in samples
    groups = GROUPS if current else LEGACY
    fields = "case operation bytes new_calls peak_requested_bytes"
    if current:
        fields += " retained_bytes"
    for key, r in read_csv(root / "allocations.csv", fields):
        require(key not in memory and sizes.get(key[0]) == r["bytes"], f"Invalid heap row {key}")
        require(min(r.values()) >= 0, f"Negative measurement {key}")
        memory[key] = r
    peer = any(op == "lt_view" for _, op in samples)
    keys = {(case, op) for case in CASES for group in groups.values() for op in group
            if (op != "lt_view" or peer)
            and (case != "records" or op not in ("find_view", "view_and_find"))}
    require(samples.keys() == memory.keys() == keys, "Incomplete or unknown operation set")
    summary = [["case", "operation", "bytes", "median_ns", "p95_ns", "MiB_per_s",
                "new_calls", "peak_requested_bytes"]]
    lines = ["# Native Bencode measurements", "",
             f"Each row uses {total} batch averages. The p95 uses the nearest rank. "
             "MiB/s counts wire bytes, including borrowed payloads. The projection-only row "
             "starts with an existing index. Heap figures count requested bytes in a separate "
             "instrumented process. See the benchmark README for scope and limitations.", ""]
    for title, group in groups.items():
        lines += ["## " + title, "",
                  "| Input | Operation | Bytes | Median µs | p95 µs | MiB/s | New calls | Peak B |",
                  "|---|---|---:|---:|---:|---:|---:|---:|"]
        for case in CASES:
            for op in group:
                key = case, op
                if key not in keys:
                    continue
                require(samples[key].keys() == set(range(1, total + 1)),
                        f"Incomplete trials {key}")
                values = sorted(samples[key].values())
                med, p95 = values[total // 2], values[(95 * total + 99) // 100 - 1]
                size = sizes[case]
                rate = size * 1e9 / med / (1024 * 1024)
                calls, peak = memory[key]["new_calls"], memory[key]["peak_requested_bytes"]
                summary.append([case, op, size, f"{med:.3f}", f"{p95:.3f}", f"{rate:.2f}",
                                calls, peak])
                lines.append(f"| {case} | `{op}` | {size:,} | {med / 1000:.3f} | "
                             f"{p95 / 1000:.3f} | {rate:,.1f} | {calls:,} | {peak:,} |")
        lines.append("")
    summary_path = root / ("bencode-summary.csv" if current else "summary.csv")
    with summary_path.open("w", encoding="utf-8", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summary)
    (root / "tables.md").write_text("\n".join(lines), encoding="utf-8")
    print(f"{len(keys)} workloads validated, {total * len(keys)} batch samples")
    return total


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path)
    render(parser.parse_args().results)
