#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Run the five bounded CBOR LibFuzzer targets with ASan and UBSan and keep failure artifacts."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cbor_runner import SANITIZE, TESTS, arguments, build_command, configure, failed


SURFACES = {
    "readers": "fuzz.cpp",
    "semantics": "fuzz_semantics.cpp",
    "encoder": "fuzz_encoder.cpp",
    "dom": "fuzz_dom.cpp",
    "wire": "fuzz_wire.cpp",
}


def seed_inputs(surface: str) -> set[bytes]:
    """Combine the imported corpus with the revision 25 directed and truncated inputs."""
    fixtures = json.loads((TESTS / "corpus-manifest.json").read_bytes())["fixtures"]
    if len(fixtures) != 338:
        raise SystemExit("Expected all 338 CBOR fixtures")
    seeds = {bytes.fromhex(case["hex"]) for case in fixtures}
    seeds.update(bytes.fromhex(value) for value in (
        "d8184100", "d8185f4041814100ff", "d8185f42d818425f414200ffff",
        "c48221182a", "c249010000000000000000",
        "7f6061ffff", "5f4060ff", "820118", "a200010218",
    ))
    seeds.add(bytes.fromhex("c07818") + b"1970-01-01T00:00:00.125Z")
    if surface == "encoder":
        programs = [
            bytes([0, 6, 0, 32, 0]),
            bytes([0, 10, 2, 6, 0, 5, 1, 12, 0, 32, 0]),
            bytes([1, 13, 0, 15, 0, 32, 0]),
            bytes([2, 11, 0, 12, 0, 33, 0, 6, 0, 32, 0]),
            bytes([0, 18, 0, 20, 0, 21, 0, 22, 0, 32, 0]),
            bytes([0, 25, 0, 27, 0, 28, 0, 29, 0, 32, 0]),
        ]
        seeds.update(programs)
        seeds.update(program[:-2] for program in programs)
    return seeds


def run(args: argparse.Namespace, surface: str) -> int:
    """Keep the input corpus immutable by giving mutations their own writable directory."""
    destination = (args.output / surface).absolute()
    destination.mkdir(parents=True)
    seeds = destination / "seeds"
    generated = destination / "generated"
    artifacts = destination / "artifacts"
    for folder in (seeds, generated, artifacts):
        folder.mkdir()
    for data in sorted(seed_inputs(surface)):
        (seeds / sha256(data).hexdigest()).write_bytes(data)
    executable = destination / "fuzz"
    flags = ["-O1", "-g", "-fsanitize=fuzzer,address,undefined", *SANITIZE]
    command = build_command(args, flags, TESTS / SURFACES[surface], executable)
    print(f"Building {surface}", flush=True)
    build_log = destination / "build.log"
    with build_log.open("xb") as stream:
        built = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=False)
    if built.returncode:
        sys.stderr.buffer.write(build_log.read_bytes())
        return built.returncode
    command = [
        str(executable), f"-runs={args.runs}", f"-seed={args.seed}", "-max_len=4096",
        "-timeout=60", "-rss_limit_mb=2048", "-print_final_stats=1",
        "-artifact_prefix=" + str(artifacts) + os.sep, str(generated), str(seeds),
    ]
    print(f"Running {surface}: {args.runs} executions, seed {args.seed}", flush=True)
    run_log = destination / "run.log"
    with run_log.open("xb") as stream:
        result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=False)
    log = run_log.read_bytes()
    count = re.search(rb"^stat::number_of_executed_units:\s*(\d+)$", log, re.MULTILINE)
    # LibFuzzer can execute the entire initial corpus even for a smaller requested count.
    executed = int(count[1]) if count else 0
    if failed(result.returncode, log) or executed < args.runs or any(artifacts.iterdir()):
        sys.stderr.buffer.write(b"\n".join(log.splitlines()[-50:]) + b"\n")
        print(f"Failure artifacts preserved in {destination}", file=sys.stderr)
        return result.returncode or 1
    print(f"PASS: {surface}, {executed} executions")
    return 0


def main() -> int:
    parser = arguments(__doc__)
    parser.add_argument("--output", type=Path, required=True, help="fresh results directory")
    parser.add_argument("--runs", type=int, default=50000)
    parser.add_argument("--seed", type=int, default=1511506096)
    parser.add_argument("--surfaces", nargs="+", choices=list(SURFACES), default=list(SURFACES))
    args = configure(parser)
    if args.runs <= 0:
        parser.error("--runs must be positive")
    if len(set(args.surfaces)) != len(args.surfaces):
        parser.error("Duplicate surface")
    for surface in args.surfaces:
        if (args.output / surface).exists():
            parser.error(f"Results already exist for {surface}, choose a fresh --output")
    for surface in args.surfaces:
        status = run(args, surface)
        if status:
            return status
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
