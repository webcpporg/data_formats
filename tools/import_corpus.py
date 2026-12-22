# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Generate offline typed fixtures from pinned upstream EDN, without running the CBOR library.

The small EDN reader preserves integer precision, ordered arbitrary map keys, tags and signed
zero. Successful semantic expectations come ONLY from upstream decoded fields. The separate
rejection classifier describes RFC syntax/UTF-8 failures and our selected depth/framing policy;
it never supplies semantic expectations for successful input.
"""

import argparse
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import sys

sys.setrecursionlimit(10000)
ROOT = Path(__file__).resolve().parents[1]
WG_PIN = "7e84843b646676a715d4da21c719f263e4c43440"
QCBOR_PIN = "4cde6de67d888a7ba8cbfd77bedc92365032f5e8"


@dataclass
class Map:
    pairs: list


@dataclass
class Tag:
    number: int
    value: object


@dataclass
class Simple:
    value: int


UNDEFINED = object()


class Edn:
    """Read only the explicit EDN syntax used by the pinned files, rejecting unknown syntax."""

    pattern = re.compile(
        r'\s+|\#[^\n]*|"(?:\\.|[^"\\])*"|h\'[^\']*\'|[{}\[\]():,]|[^\s{}\[\]():,]+'
    )

    def __init__(self, text):
        self.tokens = [m.group() for m in self.pattern.finditer(text)
                       if not m.group().isspace() and not m.group().startswith("#")]
        self.at = 0

    def peek(self):
        while self.at < len(self.tokens) and self.tokens[self.at] == ",":
            self.at += 1
        return self.tokens[self.at] if self.at < len(self.tokens) else ""

    def take(self):
        value = self.peek()
        if not value:
            raise ValueError("Unexpected end of EDN")
        self.at += 1
        return value

    def value(self):
        token = self.take()
        if token.startswith('"'):
            return json.loads(token)
        if token.startswith("h'"):
            return bytes.fromhex(token[2:-1])
        if token in ("[", "{", "("):
            end = {"[": "]", "{": "}", "(": ")"}[token]
            if self.peek() == "_":
                self.take()
            values = []
            while self.peek() != end:
                key = self.value()
                if token == "{":
                    if self.take() != ":":
                        raise ValueError("Expected map colon")
                    values.append((key, self.value()))
                else:
                    values.append(key)
            self.take()
            if token == "{":
                return Map(values)
            if token == "(":
                if not values or not isinstance(values[0], (str, bytes)):
                    raise ValueError("Unsupported streamed EDN string")
                return values[0][:0].join(values)
            return values
        if token == "simple":
            if self.take() != "(":
                raise ValueError("Expected simple argument")
            argument = self.value()
            if self.take() != ")":
                raise ValueError("Expected simple closing")
            return Simple(argument)
        literals = {"true": True, "false": False, "null": None, "undefined": UNDEFINED,
                    "Infinity": math.inf, "-Infinity": -math.inf, "NaN": math.nan}
        if token in literals:
            return literals[token]
        if re.fullmatch(r"-?0x[0-9a-fA-F]+", token):
            number = int(token, 16)
        elif re.fullmatch(r"-?[0-9]+", token):
            number = int(token)
        elif re.fullmatch(r"-?[0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?", token):
            number = float(token)
        else:
            raise ValueError(f"Unsupported EDN token: {token}")
        if self.peek() == "(":
            self.take()
            value = self.value()
            if self.take() != ")":
                raise ValueError("Expected tag closing")
            if not isinstance(number, int):
                raise ValueError("A CBOR tag number must be an integer")
            return Tag(number, value)
        return number

    def document(self):
        value = self.value()
        if self.peek():
            raise ValueError("Trailing EDN tokens")
        return value


def trace(value):
    """Canonical typed event trace derived from EDN values, never from encoded CBOR."""
    if value is UNDEFINED:
        return "undefined;"
    if value is None:
        return "null;"
    if isinstance(value, bool):
        return "true;" if value else "false;"
    if isinstance(value, Simple):
        return f"simple:{value.value};"
    if isinstance(value, Tag):
        return f"tag:{value.number};" + trace(value.value)
    if isinstance(value, int):
        argument = -1-value if value < 0 else value
        if argument <= 0xffffffffffffffff:
            return f"{'n' if value < 0 else 'u'}:{argument};"
        magnitude = argument.to_bytes((argument.bit_length()+7)//8, "big")
        return f"tag:{3 if value < 0 else 2};b:{magnitude.hex()};"
    if isinstance(value, float):
        return "nan;" if math.isnan(value) else "f:" + struct.pack(">d", value).hex() + ";"
    if isinstance(value, str):
        return "s:" + value.encode("utf-8").hex() + ";"
    if isinstance(value, bytes):
        return "b:" + value.hex() + ";"
    if isinstance(value, list):
        return "a[" + "".join(map(trace, value)) + "]"
    if isinstance(value, Map):
        return "m{" + "".join(trace(k)+trace(v) for k, v in value.pairs) + "}"
    raise TypeError(type(value))


def depth(value):
    if isinstance(value, list):
        return 1 + max((depth(v) for v in value), default=0)
    if isinstance(value, Map):
        return 1 + max((max(depth(k), depth(v)) for k, v in value.pairs), default=0)
    if isinstance(value, Tag):
        return depth(value.value)
    return 0


def common_value(value):
    """The exact shared DOM domain, selected from EDN semantics rather than encoded bytes."""
    if value is None or isinstance(value, (bool, str)):
        return True
    if isinstance(value, int):
        return -(1 << 63) <= value <= (1 << 64)-1
    if isinstance(value, list):
        return all(common_value(v) for v in value)
    if isinstance(value, Map):
        return all(isinstance(k, str) and common_value(v) for k, v in value.pairs)
    return False


class Rejection(Exception):
    def __init__(self, code, offset):
        self.code, self.offset = code, offset


def rejection(data):
    """Classify malformed fixture syntax directly under RFC 8949, with a depth capacity of 64."""
    def fail(code, offset):
        raise Rejection(code, offset)

    def item(at, nesting=0):
        start = at
        if at == len(data):
            fail(1, at)
        major, ai = data[at] >> 5, data[at] & 31
        at += 1
        if ai in (28, 29, 30):
            fail(2, start)
        if ai == 31 and major not in (2, 3, 4, 5):
            fail(3 if major == 7 else 4, start)
        argument = ai
        if 24 <= ai <= 27:
            width = 1 << (ai-24)
            if width > len(data)-at:
                fail(1, len(data))
            argument = int.from_bytes(data[at:at+width], "big")
            at += width
        if major == 7 and ai == 24 and argument < 32:
            fail(6, start)
        if major == 6:
            return item(at, nesting)
        if major in (4, 5):
            if nesting == 64:
                fail(15, start)
            if ai == 31:
                count = 0
                while True:
                    if at == len(data):
                        fail(1, at)
                    if data[at] == 255:
                        if major == 5 and count % 2:
                            fail(3, at)
                        return at+1
                    at = item(at, nesting+1)
                    count += 1
            for _ in range(argument * (2 if major == 5 else 1)):
                at = item(at, nesting+1)
            return at
        if major in (2, 3):
            if ai == 31:
                while True:
                    if at == len(data):
                        fail(1, at)
                    if data[at] == 255:
                        return at+1
                    if data[at] >> 5 != major or data[at] & 31 == 31:
                        fail(5, at)
                    at = item(at, nesting)
            if argument > len(data)-at:
                fail(1, len(data))
            if major == 3:
                try:
                    data[at:at+argument].decode("utf-8")
                except UnicodeDecodeError as error:
                    fail(7, at+error.start)
            return at+argument
        return at

    try:
        end = item(0)
        if end != len(data):
            return 8, end
    except Rejection as error:
        return error.code, error.offset
    raise ValueError(f"Expected malformed fixture, got structurally valid bytes: {data.hex()}")


def generate():
    fixtures = []
    sources = []
    for path in sorted((ROOT / "test/cbor/external/cbor-wg").rglob("*.edn")):
        contents = path.read_text()
        parsed = Edn(contents).document()
        if not isinstance(parsed, Map):
            raise ValueError("Expected an EDN fixture document map")
        document = dict(parsed.pairs)
        relative = path.relative_to(ROOT / "test/cbor/external/cbor-wg").as_posix()
        sources.append({
            "path": path.relative_to(ROOT).as_posix(),
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
            "url": f"https://github.com/cbor-wg/cbor-test-vectors/blob/{WG_PIN}/{relative}",
            "commit": WG_PIN,
            "license": "BSD-2-Clause",
        })
        for index, raw in enumerate(document["tests"]):
            if not isinstance(raw, Map):
                raise ValueError("Expected an EDN fixture entry map")
            entry = dict(raw.pairs)
            encoded = entry["encoded"]
            failed = entry.get("fail", document.get("fail", False))
            semantic = failed and entry["description"].startswith("date:")
            expected = ""
            error, offset = 0, None
            deviation = None
            if failed:
                error, offset = (13, 0) if semantic else rejection(encoded)
            else:
                expected = trace(entry["decoded"])
                if depth(entry["decoded"]) > 64:
                    failed = True
                    error, offset = rejection(encoded)
                    deviation = (
                        "Valid CBOR exceeds selected default max_depth=64; resource rejection."
                    )
            fixtures.append({
                "id": f"wg/{relative}#{index}",
                "description": entry["description"],
                "hex": encoded.hex(),
                "accepted": not failed,
                "semantic": semantic,
                "common": not failed and common_value(entry.get("decoded", UNDEFINED)),
                "error": error,
                "offset": offset,
                "trace": expected,
                "roundtrip": entry.get("roundtrip", True),
                "layer": (
                    "tag semantics" if semantic else "resource" if deviation else "syntax/UTF-8"
                ),
                "deviation": deviation,
                "source": sources[-1]["url"],
            })
    path = ROOT / "test/cbor/external/qcbor/not_well_formed_cbor.h"
    sources.append({
        "path": path.relative_to(ROOT).as_posix(),
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "url": (
            f"https://github.com/laurencelundblade/QCBOR/blob/{QCBOR_PIN}/"
            "test/not_well_formed_cbor.h"
        ),
        "commit": QCBOR_PIN,
        "license": "BSD-3-Clause",
        "configuration": (
            "All QCBOR_DISABLE_* macros undefined; all conditional vectors retained."
        ),
    })
    matches = re.findall(r"\{\(uint8_t\[\]\)\{([^}]+)\},\s*(\d+)\}", path.read_text())
    if len(matches) != 122:
        raise ValueError(f"Pinned QCBOR fixture count changed: {len(matches)}")
    for index, (raw, length) in enumerate(matches):
        values = bytes(int(part.strip(), 0) for part in raw.split(",") if part.strip())
        if len(values) != int(length):
            raise ValueError("QCBOR declared length differs from initializer")
        error, offset = rejection(values)
        fixtures.append({
            "id": f"qcbor/not_well_formed_cbor.h#{index}",
            "description": "Not-well-formed vector, all upstream optional features enabled",
            "hex": values.hex(),
            "accepted": False,
            "semantic": False,
            "common": False,
            "error": error,
            "offset": offset,
            "trace": "",
            "roundtrip": False,
            "layer": "syntax/UTF-8",
            "deviation": None,
            "source": sources[-1]["url"],
        })
    manifest = {
        "schema": 1,
        "generator": "tools/import_corpus.py",
        "semantic_expectations": "Upstream decoded EDN fields, normalized to typed event traces.",
        "rejections": "Independent offline RFC syntax classifier; selected defaults max_depth=64.",
        "roundtrip": (
            "Upstream expectation retained separately; "
            "wire identity is not inferred from DOM mapping."
        ),
        "sources": sources,
        "fixtures": fixtures,
    }
    header = [
        "// Copyright (c) 2026 WebCpp.org",
        "//",
        "// Distributed under the Boost Software License, Version 1.0. (See",
        "// accompanying file LICENSE_1_0.txt or copy at",
        "// https://www.boost.org/LICENSE_1_0.txt)",
        "",
        "// Generated by tools/import_corpus.py. Do not edit.",
        "// Derived from IETF CBOR WG (BSD-2-Clause) and QCBOR (BSD-3-Clause).",
        "// Original sources, licenses and immutable pins are retained in test/cbor/external.",
        "// Keep each generated fixture on one line for reproducible source correspondence.",
        "// clang-format off",
        "#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_CORPUS_DATA_HPP",
        "#define WEBCPP_DATA_FORMATS_CBOR_TEST_CORPUS_DATA_HPP",
        "#include <array>",
        "#include <cstddef>",
        "#include <optional>",
        "#include <string_view>",
        "namespace corpus {",
        "struct fixture {",
        "    std::string_view id{};",
        "    std::string_view hex{};",
        "    std::string_view trace{};",
        "    bool accepted{};",
        "    bool semantic{};",
        "    bool common{};",
        "    int error{};",
        "    std::optional<std::size_t> offset{};",
        "};",
        f"inline constexpr std::array<fixture,{len(fixtures)}> cases{{{{",
    ]
    for fixture in fixtures:
        offset = "std::nullopt" if fixture["offset"] is None else str(fixture["offset"])
        fields = [
            json.dumps(fixture["id"]), json.dumps(fixture["hex"]), json.dumps(fixture["trace"]),
            str(fixture["accepted"]).lower(), str(fixture["semantic"]).lower(),
            str(fixture["common"]).lower(), str(fixture["error"]), offset,
        ]
        names = ["id", "hex", "trace", "accepted", "semantic", "common", "error", "offset"]
        if len(names) != len(fields):
            raise ValueError("Corpus fixture field count mismatch")
        values = [f".{name} = {value}" for name, value in zip(names, fields)]
        header.append("  {" + ", ".join(values) + "},")
    header += ["},};", "} // namespace corpus", "#endif", "// clang-format on", ""]
    return {
        "test/cbor/corpus_data.hpp": "\n".join(header),
        "test/cbor/corpus-manifest.json": json.dumps(manifest, indent=2, ensure_ascii=True) + "\n",
    }


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check",action="store_true")
    args=parser.parse_args()
    generated=generate()
    for name,contents in generated.items():
        path=ROOT/name
        if args.check:
            if not path.is_file() or path.read_text()!=contents:
                raise SystemExit(f"Generated corpus is stale: {name}")
        else:
            path.parent.mkdir(parents=True,exist_ok=True)
            path.write_text(contents)
    count=json.loads(generated["test/cbor/corpus-manifest.json"])["fixtures"]
    print(f"PASS: {len(count)} independent corpus fixtures")


if __name__=="__main__":
    main()
