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
        self.fixture("x,y,4", 2)

    def fixture(self, workload, count):
        self.write("checks.csv", f"case,operation,bytes,iterations\n{workload},{count}\n")
        self.write("allocations.csv",
                   "case,operation,bytes,new_calls,peak_requested_bytes,retained_bytes\n"
                   f"{workload},2,8,4\n")
        for n, value in enumerate((5, 7, 11), 1):
            samples = [f"{workload},{i},{count},{count * value}"
                       for i in range(1, collect.BATCHES + 1)]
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
        self.assertGreater(float(data[0]["MiB_per_s"]), 0)

    def test_cbor_view_latency(self):
        for operation in ("view_lazy", "index_reuse"):
            with self.subTest(operation=operation):
                self.fixture(f"records,{operation},36027", 16_384)
                collect.summarize(self.root, 3)
                with (self.root / "summary.csv").open() as stream:
                    row, = csv.DictReader(stream)
                self.assertEqual(float(row["median_ns"]), 7)
                self.assertEqual(row["MiB_per_s"], "")

    def test_fixed_index_throughput(self):
        self.fixture("records,view_index_fixed,36027", 3)
        collect.summarize(self.root, 3)
        with (self.root / "summary.csv").open() as stream:
            row, = csv.DictReader(stream)
        self.assertGreater(float(row["MiB_per_s"]), 0)

    def test_old_cbor_view_inventory(self):
        for operation in ("view_lazy", "index_reuse"):
            for case, size, count in (("small", 20, 300), ("records", 36027, 3),
                                      ("binary", 262168, 4)):
                with self.subTest(operation=operation, case=case):
                    self.fixture(f"{case},{operation},{size}", count)
                    with self.assertRaisesRegex(ValueError, operation):
                        collect.summarize(self.root, 3)

    def test_invalid_cbor_view_batch(self):
        for operation in ("view_lazy", "index_reuse"):
            workload = f"records,{operation},36027"
            self.fixture(workload, 16_384)
            samples = (self.root / "timing.csv").read_text(encoding="utf-8").splitlines()
            for bad in (f"{workload},1,3,15", f"{workload},1,16384,0", ""):
                with self.subTest(operation=operation, bad=bad):
                    self.write("timing.csv", "\n".join([samples[0], bad, *samples[2:]]) + "\n")
                    with self.assertRaisesRegex(ValueError, operation):
                        collect.summarize(self.root, 3)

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
