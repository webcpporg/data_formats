# Native Bencode measurements

This driver uses the [family sampler](../README.md). It separates borrowed
reads, event processing, typed construction, projection and output. All inputs
are valid canonical Bencode. The benchmark uses no intermediate Bencode DOM.

## Reproduce

Run from this directory with Apple Clang or Linux GCC, Python 3, Bash and an extracted Boost 1.93.0.
Use absolute paths to the WebCPP superproject, the Wire source directory (the
one that holds `include/webcpp/wire`) and the Boost release. A clean output
directory keeps each experiment independent.

```sh
export WEBCPP=/path/to/webcpp
export WIRE=/path/to/wire/source
export BOOST=/path/to/boost_1_93_0
export CXX=clang++
bash run.sh /tmp/bencode-check --check
bash run.sh /tmp/bencode-native run
python3 tables.py /tmp/bencode-native/results/bencode
```

To include the optional libtorrent view, set `LIBTORRENT` to a clean checkout of
[libtorrent v2.1.3](https://github.com/arvidn/libtorrent/tree/87b77c039e98200e0e7625ddc5bdc55b44c7f2c1)
before running the script. The driver checks the commit and compiles the
needed sources alongside the benchmark. No network access or external
Bencode backend is required by WebCPP.

`--check` builds both programs and verifies every result without timing.
On an idle host, `run` keeps five raw timing files, heap counts, type sizes,
the family summary and Bencode tables in `results/bencode/`. The Python command
regenerates the pooled Bencode summary and tables from the raw CSV files. It rejects missing batches, duplicate measurements,
inconsistent sizes and missing operations.

## Inputs

Each record has two fields, an unsigned `id` and opaque `payload` bytes.
The fixture builder writes the fields in ascending key order independently
of the library encoder. Each implementation receives the same bytes.
The batch uses a Boost.Container vector of records. These are synthetic
schema examples, not protocol-valid torrent files or DHT packets.

| Input | Wire bytes | Repetitions per batch | Data |
|---|---:|---:|---|
| small | 24 | 300 | ID 42 and the three bytes 41 00 ff in hexadecimal |
| binary | 262,174 | 4 | ID 2147483648 and a 262,140-byte repeating 00 to ff sequence |
| records | 41,814 | 3 | Array of 1,024 records with IDs 0 to 1023 and payloads such as `record-payload-42` |

## Read the tables

* Compare **view** with **lt_view** for a fresh borrowed index and release.
  The latter uses `libtorrent::bdecode`. The libraries have different validation
  policies. These valid inputs give comparable outputs, with no claim of
  equivalent handling of malformed input. **view_estimated** reserves the known token count before indexing.
  **view_fixed** supplies the WebCPP
  index storage in advance.
* **events** feeds one buffer. **events_64** feeds chunks of up to 64 bytes
  to the same named event counter. The handler counts tokens, payload bytes
  and completed documents. It does no schema conversion or key order check.
  These rows measure a structural consumer, with a different job from an index.
* **find_view** validates and selects the encoded `payload` field directly.
  **view_and_find** builds the index first, then locates the same field.
  The root of `records` is an array, so both object-only rows are omitted.
* **cursor** pulls every native event of the stable buffer with `cursor`
  and counts tokens and payload bytes like the event handler. It checks key
  order, unlike **events**.
* **decode_into**, **parser_for_64**, **codecs_decode** and **view_and_project**
  construct an owning typed destination from the same wire data. The second
  operation receives fragments of at most 64 bytes. A small record fits in
  one such fragment. **project_only** starts with an existing index and
  excludes the cost and storage of that index. **cursor_typed** fills the
  same destination with the shared `wire::typed_reader`, pumped from the
  cursor through `adapters::wire_cursor`. It compares the native direct
  handler with the format-independent Wire path.
* **encode_string** and **codecs_encode** each produce a complete owning buffer.
  **serializer_64** drains a fresh serializer through a 64-byte scratch
  buffer. It excludes the cost of collecting that output into a second buffer.

## Measurement limits

Both programs use C++23, `-O3 -DNDEBUG` and section garbage collection.
Inputs, reference values, fixed index slots and the reusable projection index
are prepared outside measurement. Each operation runs an untimed verification
before measurement. The checks include decoded values, original ranges,
consumption and exact serializer chunks as appropriate. Timed calls include
construction and destruction of fresh results, success checks and a compiler
barrier. There are four warm-up calls and 31 timed batches per operation.
Latency is time per operation averaged within a batch using `steady_clock`.
The median and nearest-rank p95 are the 16th and 30th sorted batch averages.
Neither statistic reports individual request tail latency. Operations run
in fixed order. Use repeated runs on an otherwise idle machine to assess noise.

MiB/s normalizes by the wire size. A view can skip over a payload without
reading every byte. This metric does not measure memory bandwidth. The
separate instrumented process intercepts global C++ allocation operators
for one fresh call after verification. The table counts requested bytes
simultaneously live at the peak. It excludes stack space, allocator overhead,
preallocated inputs, preexisting indexes, direct C allocations and process RSS.
The family sampler records explicit retained-byte checkpoints separately.
A blank retained value indicates that no checkpoint was taken.

## Pooled summaries

The family summary first computes the median within each independent run.
The additional `bencode-summary.csv` and `tables.md` pool the 155 batch
averages from all five processes. The Bencode renderer also accepts the
original operation names and heap columns for historical datasets. Use
`guide.py` to generate the AsciiDoc tables from a complete result directory.

## Compare release builds of several trees

`compare.sh` builds `native` and `heap` for several reference source trees
with the same release flags, `-std=c++23 -O3 -DNDEBUG` with section garbage
collection, and the same inputs. It verifies every build, records the heap
counts once, then runs the timing program of each tree once per round, in a
rotating order, for `RUNS` rounds (five by default). Before each run it waits
up to `IDLE_WAIT` seconds for the one-minute load average to fall below
`IDLE_LOAD`, and it records the load before and after each run in `runs.csv`.
`compare.py` takes the median of the 31 batch averages of each run, reports
the median, minimum and maximum of those run medians and the pooled p95, and
divides each tree by the first one round by round. A row is marked slower or
faster only when every round differs by more than 3% in the same direction.
A change in heap calls or peak bytes is marked separately.

```sh
export WEBCPP=/path/to/webcpp BOOST=/path/to/boost_1_93_0
export WIRE=/path/to/wire/source RUNS=5 IDLE_LOAD=8 IDLE_WAIT=120
bash compare.sh /tmp/bencode-ab baseline=/path/to/old/source unit=/path/to/new/source
```

Trees that predate `cursor` simply lack its rows. On macOS the script uses
Apple Clang through `xcrun` and `-Wl,-dead_strip`. The operating system
chooses the core for each run; interleaving the trees spreads that choice
and other load over all of them. Report the load column with the results.
