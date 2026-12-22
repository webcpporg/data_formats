# Native UBJSON benchmarks

Use the [family procedure](../README.md) for release settings, workload
definitions, serial collection and raw data validation. This driver now
uses `codecs::encode`, `codecs::decode` and `codecs::decode_into`. It
checks fresh and reused destinations and serializer reads at three sizes.
The original tables below preserve their old operation labels and describe
earlier sources. Measurements of the unified library are pending.

## Reproduce

From this directory, set `BOOST` to the extracted Boost 1.93.0 release and
`WEBCPP` to a staged superproject containing Wire, Config, Codecs and Secure.
Set `WIRE` separately if the Wire sources live elsewhere. The second command
requires an idle host after all builds and VM activity have stopped.

```sh
bash run.sh /tmp/ubjson-check --check
bash run.sh /tmp/ubjson-bench run
```

Raw data and the checked summary go to `/tmp/ubjson-bench/results/ubjson/`.

## Corpora

The small record is a literal. Each other generator starts a 64-bit linear
congruential sequence with seed 20261219 and takes its upper 53 bits.
The records fixture stores tags in `std::map` so every target visits them in
the same order. The previous `std::unordered_map` exposed different iteration
orders on native and Wasm targets. Treat the ordered version as a fresh
baseline because the destination also builds an ordered map.

| Corpus | Bytes | Content |
|---|---:|---|
| small | 27 | the shared `file_entry{"demo", 42}` |
| records | 39,943 | 1,024 file entries with lengths up to 53 bits and 16 tags in lexicographic order |
| binary | 262,183 | a name and 256 KiB of binary data, `[$U#n` |
| numbers | 147,484 | 8,192 doubles and 8,192 int64 values in two counted arrays |

## Operations

* **events**, **events_64**: the push parser with a native-event handler that
  counts events, over the whole input or in 64-byte writes.
* **cursor**: a cursor walked to its end.
* **view**: `parse_view` into a growable index from the default resource.
* **decode_into**, **parser_for_64**, **cursor_typed**: the destination filled
  through `wire::typed_reader`, by the parser over the whole input, by the
  parser in 64-byte writes, and by a cursor through `wire::drive`.
* **project_only**: `adapters::project` from an existing index;
  **view_and_project** includes the index.
* **codecs_encode**: the complete encoding into a new byte buffer through the
  serializer; **serializer_64**: the serializer drained through a 64-byte
  buffer, without collecting the output.
* **round_trip**: encode then decode_into.
* **native_handler**: a hand-written handler of named callbacks that fills
  the records manifest, against **decode_into** (the shared Wire typed reader).
* **encoder_direct**: a hand-written loop over the push encoder writing the
  records manifest, against **encoder_wire** (the Wire output traversal and
  structural writer over the same encoder, into the same sink).

## Historical results

This earlier run used 15 timed batches after three warm-ups.

Measured on 19 December 2026 from the committed sources (the hashes of
`native.cpp`, `run.sh` and every header are in `environment.txt`): Apple M5
Max (18 cores), macOS 27.0, Apple clang 21.0.0 (clang-2100.5.3.3), arm64,
Boost 1.93.0, the flags above. Other builds ran on the machine at the same
time (load averages 9.3, 12.6 and 12.6 over 1, 5 and 15 minutes before the
run, 7.8, 11.9 and 12.4 after it), so the numbers are pessimistic and noisy.
Median time per operation and throughput over the input size:

| Operation | small | records | binary | numbers |
|---|---:|---:|---:|---:|
| events | 77 ns | 79.0 us (482 MiB/s) | 2128 us (118 MiB/s) | 136.9 us (1027 MiB/s) |
| events_64 | 78 ns | 89.1 us (428 MiB/s) | 2008 us (124 MiB/s) | 174.2 us (808 MiB/s) |
| cursor | 84 ns | 85.8 us (444 MiB/s) | 2139 us (117 MiB/s) | 146.7 us (958 MiB/s) |
| view | 113 ns | 100.4 us (380 MiB/s) | 135 ns | 210.0 us (670 MiB/s) |
| parse_into | 131 ns | 146.8 us (260 MiB/s) | 3989 us (63 MiB/s) | 278.4 us (505 MiB/s) |
| parser_for_64 | 131 ns | 163.3 us (233 MiB/s) | 3946 us (63 MiB/s) | 311.0 us (452 MiB/s) |
| cursor_typed | 125 ns | 146.9 us (259 MiB/s) | 3928 us (64 MiB/s) | 275.9 us (510 MiB/s) |
| project_only | 26 ns | 34.0 us (1121 MiB/s) | 3.09 us | 131.0 us (1074 MiB/s) |
| view_and_project | 137 ns | 134.0 us (284 MiB/s) | 3.25 us | 341.1 us (412 MiB/s) |
| serialize | 150 ns | 121.7 us (313 MiB/s) | 13.8 us | 277.9 us (506 MiB/s) |
| serializer_64 | 131 ns | 129.5 us (294 MiB/s) | 18.3 us | 289.7 us (486 MiB/s) |
| round_trip | 292 ns | 273.1 us (140 MiB/s) | 3974 us (63 MiB/s) | 557.5 us (252 MiB/s) |

Native loops against the shared Wire paths, records corpus:

| Work | Native loop | Wire path |
|---|---:|---:|
| fill the manifest from the parser | native_handler 93.1 us | parse_into 146.8 us |
| write the manifest with the push encoder | encoder_direct 77.5 us | encoder_wire 106.9 us |

Reading the tables:

* The index of the binary corpus has five slots: the elements of `[$U#n`
  have none, so **view** takes 135 ns and projection copies the payload at
  once. The events, the cursor and typed parsing see one event per byte; the
  typed reader fills `std::vector<std::byte>` one element at a time, because
  its leaf conversion has no per-value state (a Wire gap). Use
  **view_and_project** for large binary values.
* The typed reader costs about 58% over the hand-written handler and the
  Wire output traversal about 38% over the hand-written encoder loop, for
  schema-independent code.
* Linux, WebAssembly and browser timings are unavailable: they were not
  measured for this stage.
