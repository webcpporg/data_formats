#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Check two release trees or export module sizes and hashes on an idle host."""

import argparse
import csv
from pathlib import Path

from collect import FORMATS, digest, require


def inventory(lane, root):
    commands = (root / "native.xml").read_text(encoding="utf-8").splitlines()
    files = {}
    for path in (root / "bin/libs/data_formats/bench").rglob("*_size.wasm"):
        if "release" not in path.parts:
            continue
        name = path.stem.removesuffix("_size")
        mode = "off" if "exception-handling-off" in path.parts else "on"
        key = name, mode
        require(key not in files, f"More than one {lane} module for {key}")
        source = path.with_name(name + "_app.o").relative_to(root)
        require(any(str(source) in line and "bench/size.cpp" in line and
                    {"-O3", "-DNDEBUG", "-std=c++23"} <= set(line.split())
                    for line in commands), f"Missing release command for {source}")
        with path.open("rb") as stream:
            require(stream.read(4) == b"\x00asm", f"Invalid Wasm header in {path}")
        files[key] = path
    require(set(files) == {(name, mode) for name in FORMATS for mode in ("on", "off")},
            f"Expected every format and both exception modes for {lane}")
    return files


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--wasip2", type=Path, required=True)
    cli.add_argument("--emscripten", type=Path, required=True)
    cli.add_argument("--output", type=Path, help="A new CSV file, omitted for verification only")
    options = cli.parse_args()
    modules = {lane: inventory(lane, getattr(options, lane)) for lane in ("wasip2", "emscripten")}
    if options.output is None:
        print("Verified both release commands and Wasm headers for all 24 modules.")
        return
    with options.output.open("x", encoding="utf-8", newline="") as stream:
        output = csv.writer(stream, lineterminator="\n")
        output.writerow(("lane", "format", "exceptions", "wasm_bytes", "sha256"))
        for lane, paths in modules.items():
            for (name, mode), path in sorted(paths.items()):
                output.writerow((lane, name, mode, path.stat().st_size, digest(path)))


if __name__ == "__main__":
    main()
