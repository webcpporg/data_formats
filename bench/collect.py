#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Verify a release build and collect serial runs only when explicitly requested."""

import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import time

FORMATS = ("bencode", "bson", "cbor", "csv", "message_pack", "ubjson")
BATCHES = 31
# These CBOR operations inspect only a header or a prepared index.
CBOR_LATENCY_ONLY = ("view_lazy", "index_reuse")
BENCH = Path(__file__).resolve().parent


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def capture(*command):
    return subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                          text=True, check=False).stdout.strip()


def sources(path):
    path = path.resolve()
    headers = sorted((path / "include").rglob("*.hpp"))
    if path == BENCH.parent:
        headers.extend(sorted(p for p in BENCH.rglob("*")
                              if p.suffix in {".cpp", ".hpp", ".py", ".sh"} or p.name == "Jamfile"))
    return {
        "revision": capture("git", "-C", path, "rev-parse", "HEAD") or "unavailable",
        "files": {str(p.relative_to(path)): digest(p) for p in headers},
    }


def environment(programs, webcpp, compiler, flags):
    cpu = platform.processor()
    if platform.system() == "Darwin":
        cpu = capture("sysctl", "-n", "machdep.cpu.brand_string")
    elif Path("/proc/cpuinfo").is_file():
        fields = Path("/proc/cpuinfo").read_text().splitlines()
        cpu = next((s.split(":", 1)[1].strip() for s in fields
                    if s.startswith("model name")), cpu)
    libraries = {"data_formats": sources(BENCH.parent)}
    for name in ("wire", "codecs", "secure", "config"):
        path = webcpp / "libs" / name
        if name == "wire" and "WIRE" in os.environ:
            path = Path(os.environ["WIRE"])
            if path.name == "include":
                path = path.parent
        libraries[name] = sources(path)
    original = (webcpp / "tools").resolve().parent
    return {"host": platform.platform(), "cpu": cpu, "compiler": compiler, "flags": flags,
            "webcpp": capture("git", "-C", original, "rev-parse", "HEAD") or "unavailable",
            "jamroot_sha256": digest(webcpp / "Jamroot"),
            "libraries": libraries, "programs": {p.name: digest(p) for p in programs}}


def rows(path, fields):
    with path.open(newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        require(reader.fieldnames == fields.split(), f"Unexpected header in {path}")
        for row in reader:
            require(None not in row and None not in row.values(), f"Malformed row in {path}")
            yield (row.pop("case"), row.pop("operation")), row


def inventory(root):
    expected = {}
    for key, row in rows(root / "checks.csv", "case operation bytes iterations"):
        size, count = int(row["bytes"]), int(row["iterations"])
        require(key not in expected and size > 0 and count > 0, f"Invalid workload {key}")
        if key[1] in CBOR_LATENCY_ONLY:
            require(count == 16_384, f"Unexpected {key[1]} batch for {key[0]}")
        expected[key] = size, count
    require(expected, "Empty workload")
    return expected


def summarize(root, rounds):
    expected = inventory(root)
    require(set(root.glob("timing-*.csv")) ==
            {root / f"timing-{n}.csv" for n in range(2, rounds + 1)},
            f"Unexpected set of timing files in {root}")
    totals = {key: [] for key in expected}
    heaps = {}
    for key, row in rows(root / "allocations.csv",
                         "case operation bytes new_calls peak_requested_bytes retained_bytes"):
        require(key not in heaps and key in expected, f"Unexpected allocation row {key}")
        require(int(row["bytes"]) == expected[key][0], f"Different heap input {key}")
        calls, peak = int(row["new_calls"]), int(row["peak_requested_bytes"])
        retained = row["retained_bytes"]
        require(min(calls, peak) >= 0 and (not retained or 0 <= int(retained) <= peak),
                f"Invalid allocation figures {key}")
        heaps[key] = calls, peak, retained
    require(heaps.keys() == expected.keys(), "Incomplete allocation inventory")
    for number in range(1, rounds + 1):
        path = root / ("timing.csv" if number == 1 else f"timing-{number}.csv")
        batches = {key: {} for key in expected}
        for key, row in rows(path, "case operation bytes sample iterations batch_ns"):
            require(key in expected, f"Unknown timing row {key}")
            index, elapsed = int(row["sample"]), int(row["batch_ns"])
            size, count = int(row["bytes"]), int(row["iterations"])
            require((size, count) == expected[key] and 1 <= index <= BATCHES and elapsed > 0,
                    f"Invalid sample {key} in {path}")
            require(index not in batches[key], f"Duplicate batch {key} in {path}")
            batches[key][index] = elapsed / count
        for key, values in batches.items():
            require(len(values) == BATCHES, f"Incomplete batches {key} in {path}")
            totals[key].append(list(values.values()))
    with (root / "summary.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(("case", "operation", "bytes", "rounds", "median_ns", "mad_ns",
                         "min_round_ns", "max_round_ns", "p95_ns", "MiB_per_s", "new_calls",
                         "peak_requested_bytes", "retained_bytes"))
        for key, batches in totals.items():
            size, _ = expected[key]
            values = sorted(v for group in batches for v in group)
            medians = [statistics.median(group) for group in batches]
            median = statistics.median(medians)
            mad = statistics.median(abs(v - median) for v in medians)
            p95 = values[math.ceil(len(values) * 0.95) - 1]
            rate = "" if key[1] in CBOR_LATENCY_ONLY else size * 1e9 / median / (1024 * 1024)
            writer.writerow((*key, size, rounds, median, mad, min(medians), max(medians), p95,
                             rate, *heaps[key]))


def run(program, mode, path):
    with path.open("x", encoding="utf-8") as stream:
        subprocess.run([program, mode], stdout=stream, check=True)


def collect(opts):
    require(len(set(opts.formats)) == len(opts.formats), "Duplicate format")
    require(opts.rounds >= 3, "Collect at least three independent rounds")
    out = opts.output.resolve()
    if opts.summarize:
        for name in opts.formats:
            summarize(out / name, opts.rounds)
        return
    require(opts.bin is not None, "Pass --bin for the release executables")
    programs = {name: (opts.bin.resolve() / f"{name}_bench", opts.bin.resolve() / f"{name}_heap")
                for name in opts.formats}
    out.mkdir(parents=True)
    for name, (native, heap) in programs.items():
        directory = out / name
        directory.mkdir()
        checks = directory / "checks.csv"
        run(native, "--check", checks)
        run(heap, "--check", directory / "heap-checks.csv")
        require(checks.read_bytes() == (directory / "heap-checks.csv").read_bytes(),
                f"Different instrumentation workloads for {name}")
        print(f"{name}: {len(inventory(directory))} verified workloads", flush=True)
    if not opts.measure:
        return
    require(opts.webcpp is not None and opts.compiler and opts.flags,
            "Pass the WebCPP source, compiler description and release flags")
    flags = opts.flags.split()
    require([flag for flag in flags if flag.startswith("-O")] == ["-O3"] and
            "-DNDEBUG" in flags and "-UNDEBUG" not in flags, "Expected -O3 -DNDEBUG")
    metadata = environment([p for pair in programs.values() for p in pair],
                           opts.webcpp, opts.compiler, opts.flags)
    metadata.update(rounds=opts.rounds, formats=opts.formats, batches=BATCHES)
    (out / "environment.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")

    def idle():
        deadline = time.monotonic() + opts.wait
        while os.getloadavg()[0] >= opts.load:
            require(time.monotonic() < deadline, "Host remained busy. No further run started.")
            time.sleep(5)
        return os.getloadavg()[0]

    for name, (native, heap) in programs.items():
        idle()
        run(native, "--sizes", out / name / "types.csv")
        run(heap, "--run", out / name / "allocations.csv")
    with (out / "runs.csv").open("x", newline="", encoding="utf-8") as log:
        writer = csv.writer(log, lineterminator="\n")
        writer.writerow(("round", "format", "load_before", "load_after"))
        for i in range(opts.rounds):
            start = i % len(opts.formats)
            for name in opts.formats[start:] + opts.formats[:start]:
                before = idle()
                file = "timing.csv" if i == 0 else f"timing-{i + 1}.csv"
                run(programs[name][0], "--run", out / name / file)
                after = os.getloadavg()[0]
                writer.writerow((i + 1, name, before, after))
                log.flush()
                require(after < opts.load, "Host load rose during a run. Inspect the raw files.")
    for name in opts.formats:
        summarize(out / name, opts.rounds)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path)
    cli.add_argument("--bin", type=Path)
    cli.add_argument("--formats", choices=FORMATS, nargs="+", default=FORMATS)
    cli.add_argument("--rounds", type=int, default=5)
    modes = cli.add_mutually_exclusive_group()
    modes.add_argument("--measure", action="store_true", help="Only on a verified idle host")
    modes.add_argument("--summarize", action="store_true", help="Read existing raw data only")
    cli.add_argument("--webcpp", type=Path)
    cli.add_argument("--compiler")
    cli.add_argument("--flags")
    cli.add_argument("--load", type=float, default=4.0)
    cli.add_argument("--wait", type=int, default=600)
    collect(cli.parse_args())
