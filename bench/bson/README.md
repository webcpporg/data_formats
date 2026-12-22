# Native BSON benchmarks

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
bash run.sh /tmp/bson-check --check
bash run.sh /tmp/bson-bench run
```

Raw data and the checked summary go to `/tmp/bson-bench/results/bson/`.

## Inputs

All inputs are generated deterministically (splitmix64, seed
`0x5eedb50e00002026`), serialized by the library and checked: the push
encoder and the serializer agree, and every typed path recovers the value.

| Input | Bytes | Content |
|---|---:|---|
| small | 36 | One `file_entry {"demo", 42}`, the shared fixture |
| records | 50,369 | A `manifest` of 1,024 file entries and 16 tags |
| binary | 262,178 | A name and 256 KiB of pseudo-random binary data |

## Historical results

The earlier table used 15 rounds. The local `tables.py` reads that original CSV layout.

Measured on an Apple M5 Max, Apple clang version 21.0.0 (clang-2100.5.3.3), macOS 27.0, in release mode.
The machine was shared with other builds during the run (load average about
16), so absolute numbers are noisy; compare rows of one run rather than
runs. The raw rows of this run are in `results/apple-m5-max-apple-clang-21.csv`;
these tables were printed by
`tables.py` from that file.

#### small (36 bytes)

| Operation | Median ns | MB/s |
|---|---:|---:|
| parser_events | 72.8 | 494.6 |
| parser_events_64 | 73.0 | 493.2 |
| cursor | 78.7 | 457.3 |
| wire_cursor_drive | 124.7 | 288.6 |
| view_index | 98.3 | 366.3 |
| view_index_arena | 83.3 | 432.4 |
| view_index_fixed | 77.8 | 462.5 |
| parse_into | 111.7 | 322.3 |
| view_project | 108.5 | 331.8 |
| push_encoder_vector | 137.0 | 262.8 |
| push_encoder_span | 49.4 | 729.0 |
| serializer_4096 | 236.3 | 152.3 |
| serialize | 285.1 | 126.3 |
| round_trip | 421.9 | 85.3 |

#### records (50369 bytes)

| Operation | Median ns | MB/s |
|---|---:|---:|
| parser_events | 87856.2 | 573.3 |
| parser_events_64 | 89195.9 | 564.7 |
| cursor | 86937.5 | 579.4 |
| wire_cursor_drive | 129170.9 | 389.9 |
| view_index | 92710.4 | 543.3 |
| view_index_arena | 88425.0 | 569.6 |
| view_index_fixed | 88145.9 | 571.4 |
| parse_into | 154616.6 | 325.8 |
| view_project | 116902.1 | 430.9 |
| push_encoder_vector | 106208.4 | 474.2 |
| push_encoder_span | 82277.1 | 612.2 |
| serializer_4096 | 221791.7 | 227.1 |
| serialize | 224293.8 | 224.6 |
| round_trip | 385975.0 | 130.5 |
| manual_cursor_loop | 107535.4 | 468.4 |
| manual_view_loop | 100750.0 | 499.9 |

#### binary (262178 bytes)

| Operation | Median ns | MB/s |
|---|---:|---:|
| parser_events | 71.7 | 3657617.2 |
| parser_events_64 | 26755.8 | 9798.9 |
| cursor | 81.7 | 3210604.9 |
| wire_cursor_drive | 124.2 | 2111274.0 |
| view_index | 105.0 | 2496933.3 |
| view_index_arena | 88.3 | 2967828.8 |
| view_index_fixed | 85.0 | 3084447.1 |
| parse_into | 3795.0 | 69085.1 |
| view_project | 3415.8 | 76753.6 |
| push_encoder_vector | 7613.3 | 34436.7 |
| push_encoder_span | 3236.7 | 81002.6 |
| serializer_4096 | 7685.8 | 34111.8 |
| serialize | 4625.8 | 56677.1 |
| round_trip | 13590.8 | 19290.8 |


## Reading the tables

* `parser_events`, `cursor` and `view_index*` validate the whole document;
  for the binary input they never copy or scan the 256 KiB payload, which is
  why they take about as long as for the small input.
* `wire_cursor_drive` against `cursor` is the cost of the generic Wire
  events over the native ones; `parse_into` and `view_project` against
  `manual_cursor_loop` and `manual_view_loop` are the cost of the shared Wire
  typed paths over hand-written decoders.
* `serializer_4096` and `serialize` run the sizing plan and the writing pass;
  `push_encoder_span` is one pass into a preallocated span.

Unavailable: Linux and WebAssembly timings (only correctness lanes were run
there) and comparisons with other BSON libraries (done by the lead outside
the library's dependencies).
