#!/usr/bin/env python3
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

"""Exercise the CSV reader with synthetic data, without running a benchmark."""

import csv
from pathlib import Path
import tempfile
import unittest

import collect


class RawData(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.write("checks.csv", "case,operation,bytes,iterations\nx,y,4,2\n")
        self.write("allocations.csv",
                   "case,operation,bytes,new_calls,peak_requested_bytes,retained_bytes\n"
                   "x,y,4,2,8,4\n")
        for n, value in enumerate((10, 14, 22), 1):
            samples = [f"x,y,4,{i},2,{value}" for i in range(1, collect.BATCHES + 1)]
            self.write("timing.csv" if n == 1 else f"timing-{n}.csv",
                       "case,operation,bytes,sample,iterations,batch_ns\n"
                       + "\n".join(samples) + "\n")

    def write(self, name, text):
        (self.root / name).write_text(text, encoding="utf-8")

    def test_statistics(self):
        collect.summarize(self.root, 3)
        with (self.root / "summary.csv").open() as stream:
            data = list(csv.DictReader(stream))
        self.assertEqual(len(data), 1)
        for key, expected in (("median_ns", 7), ("mad_ns", 2), ("p95_ns", 11),
                              ("new_calls", 2), ("peak_requested_bytes", 8), ("retained_bytes", 4)):
            self.assertEqual(float(data[0][key]), expected)

    def test_invalid_runs(self):
        for name, extra in (("timing-2.csv", "x,y,4,1,2,0\n"),
                            ("timing.csv", "x,y,4,1,2,6\n"),
                            ("allocations.csv", "x,y,4,2,8,4\n"),
                            ("checks.csv", "x,y,4,2\n")):
            with self.subTest(name=name):
                original = (self.root / name).read_text(encoding="utf-8")
                self.write(name, original + extra)
                with self.assertRaises(ValueError):
                    collect.summarize(self.root, 3)
                self.write(name, original)

    def test_incomplete_runs(self):
        with self.assertRaises(ValueError):
            collect.summarize(self.root, 4)
        self.write("timing-3.csv", "case,operation,bytes,sample,iterations,batch_ns\n")
        with self.assertRaises(ValueError):
            collect.summarize(self.root, 3)


if __name__ == "__main__":
    unittest.main()
