#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Compile and run named Data Formats CBOR tests, optionally under ASan and UBSan."""

from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cbor_runner import SANITIZE, TESTS, arguments, build_command, configure, failed


def main() -> int:
    parser = arguments(__doc__)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("tests", nargs="+", help="test names without _test.cpp, or all")
    args = configure(parser)
    available = {path.name[:-len("_test.cpp")]: path for path in sorted(TESTS.glob("*_test.cpp"))}
    if args.tests == ["all"]:
        tests = list(available.values())
    else:
        for name in args.tests:
            if name not in available:
                parser.error(f"Test does not exist: {name}")
        tests = [available[name] for name in args.tests]
    if not tests:
        parser.error("No tests selected")
    flags = ["-Wall", "-Wextra", "-Wpedantic", "-Werror"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", *SANITIZE]
    with tempfile.TemporaryDirectory(prefix="webcpp-cbor-") as temporary:
        for test in tests:
            executable = Path(temporary) / test.stem
            print(f"Compiling {test.name}", flush=True)
            command = build_command(args, flags, test, executable)
            built = subprocess.run(command, check=False)
            if built.returncode:
                return built.returncode
            result = subprocess.run([executable], capture_output=True, check=False)
            sys.stdout.buffer.write(result.stdout)
            sys.stderr.buffer.write(result.stderr)
            if failed(result.returncode, result.stdout + result.stderr):
                return result.returncode or 1
    print(f"PASS: {len(tests)} test executable(s)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
