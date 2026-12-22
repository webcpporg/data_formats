# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Print the results.csv of a benchmark run as Markdown or AsciiDoc tables, one per input."""

import csv
import sys


def main() -> int:
    if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and sys.argv[2] not in ("md", "adoc")):
        print("usage: tables.py RESULTS_CSV [md|adoc]", file=sys.stderr)
        return 2
    style = sys.argv[2] if len(sys.argv) == 3 else "md"
    with open(sys.argv[1], newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    inputs: dict[str, list[dict[str, str]]] = {}
    for row in rows:
        inputs.setdefault(row["input"], []).append(row)
    for name, items in inputs.items():
        size = items[0]["bytes"]
        print(f"{'####' if style == 'md' else '==='} {name} ({size} bytes)\n")
        if style == "adoc":
            print('[cols="3,2,2",options="header"]\n|===\n|Operation |Median ns |MB/s')
            for r in items:
                print(f"|{r['operation']} |{float(r['median_ns']):.1f} |{float(r['mb_per_s']):.1f}")
            print("|===\n")
        else:
            print("| Operation | Median ns | MB/s |\n|---|---:|---:|")
            for r in items:
                median, rate = float(r['median_ns']), float(r['mb_per_s'])
                print(f"| {r['operation']} | {median:.1f} | {rate:.1f} |")
            print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
