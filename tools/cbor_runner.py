# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Native build inputs and diagnostic checks shared by the two CBOR verification commands."""

import argparse
import os
from pathlib import Path
import re
import shutil
import sys
from typing import Optional


LIBRARY = Path(__file__).resolve().parents[1]
TESTS = LIBRARY / "test/cbor"
SANITIZE = ["-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
DIAGNOSTIC = re.compile(
    rb"runtime error:|ERROR:|SUMMARY:|WARNING:|AddressSanitizer:DEADLYSIGNAL"
)


def arguments(description: Optional[str]) -> argparse.ArgumentParser:
    """Keep the native verifier and LibFuzzer clients on the same dependency selection."""
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--webcpp", type=Path, required=True, help="WebCpp superproject root")
    parser.add_argument("--dependencies", type=Path, help="dependency tree, defaults to --webcpp")
    parser.add_argument("--boost", type=Path, help="Boost include or source directory")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "clang++"))
    parser.add_argument("--no-exceptions", action="store_true")
    return parser


def configure(parser: argparse.ArgumentParser) -> argparse.Namespace:
    """Resolve the toolchain before building any target."""
    args = parser.parse_args()
    for key in ("CPATH", "CPLUS_INCLUDE_PATH", "C_INCLUDE_PATH"):
        os.environ.pop(key, None)
    args.compiler = shutil.which(args.compiler)
    if args.compiler is None:
        parser.error("C++ compiler is unavailable")
    if args.boost is None:
        candidates = (
            args.webcpp / ".local/boost-source",
            Path("/opt/homebrew/opt/boost/include"),
            Path("/usr/include"),
        )
        args.boost = next(
            (p for p in candidates if (p / "boost/system/result.hpp").is_file()), None
        )
        if args.boost is None:
            parser.error("Boost headers are unavailable, pass --boost")
    return args


def build_command(args: argparse.Namespace, flags: list[str], source: Path, exe: Path) -> list[str]:
    """Select the same support units as the CBOR test targets, including Wire and the DOM."""
    command = [
        args.compiler, "-std=c++23", "-DBOOST_ALL_NO_LIB=1", "-DBOOST_CHARCONV_NO_LIB=1",
        *flags, "-I", str(LIBRARY / "include"), "-I", str(args.webcpp / "libs/config/include"),
        "-isystem", str(args.boost), str(source),
    ]
    dependencies = args.dependencies or args.webcpp
    for library in ("wire", "codecs", "secure", "document"):
        command += ["-I", str(dependencies / "libs" / library / "include")]
    if args.no_exceptions:
        command += ["-fno-exceptions", "-DWEBCPP_NO_EXCEPTIONS",
                    str(args.webcpp / "tools/throw_exception.cpp")]
    if source.stem == "allocation_test":
        command.append(str(TESTS / "allocation_support/hooks.cpp"))
    if source.stem in {"boost_json_test", "document_test", "corpus_test", "fuzz_dom"}:
        command.append(str(args.webcpp / "tools/boost_json.cpp"))
        # Boost.JSON 1.93 uses Boost.Charconv for floating-point conversion.
        root = args.boost / "libs/charconv/src"
        if not root.is_dir():
            root = args.webcpp / ".local/boost-source/libs/charconv/src"
        if not root.is_dir():
            raise SystemExit("The Boost.JSON bridge needs Boost.Charconv sources under --boost "
                             "or .local/boost-source")
        command += ["-DBOOST_CHARCONV_SOURCE=1", str(root / "from_chars.cpp"),
                    str(root / "to_chars.cpp")]
    return [*command, "-o", str(exe)]


def failed(status: int, output: bytes) -> bool:
    """A recovering runtime can report undefined behavior and still exit successfully."""
    if DIAGNOSTIC.search(output):
        print("Sanitizer diagnostic in program output", file=sys.stderr)
        return True
    return status != 0
