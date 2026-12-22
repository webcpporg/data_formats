# Native MessagePack benchmarks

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
bash run.sh /tmp/message_pack-check --check
bash run.sh /tmp/message_pack-bench run
```

Raw data and the checked summary go to `/tmp/message_pack-bench/results/message_pack/`.

## Inputs

An independent writer in `native.cpp` produces the bytes in minimal formats.
The program first checks that the library's `codecs::encode` writes exactly the same
bytes for each corpus.

| Corpus | Bytes | Content |
|---|---:|---|
| small | 37 | The shared manifest fixture: one `file_entry` `{"name":"demo","length":42}` and the tag `k=v` |
| records | 36,785 | A manifest of 1,024 entries named `dir/file-N.bin`, sizes from splitmix64 with seed `0x6d736770`, no tags |
| binary | 262,169 | A record with a 7-byte str label and a 262,144-byte bin of the repeating bytes 00 to ff |

## Operations

| Operation | What runs |
|---|---|
| parser_events | `basic_parser` with an `on_event` counter over the whole input, as final |
| parser_events_64 | The same parser fed in chunks of at most 64 bytes |
| cursor | `cursor` traversal, every event |
| view | `parse_view` building a growable index with the default memory resource, then destroying it |
| view_fixed | `parse_view` into caller index records, no allocation for the index |
| cursor_by_hand | The native direct loop: cursor events read by hand into the manifest, no Wire, no UTF-8 check |
| decode_into | `codecs::decode_into`: the recognizer drives `wire::typed_reader`, closed records, UTF-8 checked |
| wire_drive | `wire::drive` from the cursor into `adapters::typed_reader`, the shared Wire pump |
| view_project | `parse_view` followed by `adapters::project` |
| encoder | Hand-written encoder calls into a reused vector |
| adapters_write | `adapters::write`: the Wire output traversal into the same encoder |
| serializer_4096 | The pull serializer read with a 4,096-byte buffer, reset per run |
| round_trip | `codecs::encode` then `codecs::decode_into` |

## Historical results

This earlier table used the best of seven batches.

Measured on 2026-12-19 on this Mac, release build. Other processes shared the
machine: the one-minute load average was 5.7 before the run and 6.0 after it.

```text
Apple clang version 21.0.0 (clang-2100.5.3.3)
Target: arm64-apple-darwin27.0.0
Darwin 27.0.0 arm64
Boost 1.93.0
Flags -std=c++23 -O3 -DNDEBUG
```

| Corpus | Operation | ns per operation | MB/s |
|---|---|---:|---:|
| small | parser_events | 98.0 | 377.6 |
| small | parser_events_64 | 97.9 | 378.0 |
| small | cursor | 94.5 | 391.7 |
| small | view | 125.2 | 295.6 |
| small | view_fixed | 108.4 | 341.3 |
| small | cursor_by_hand | 167.8 | 220.5 |
| small | parse_into | 279.3 | 132.5 |
| small | wire_drive | 287.9 | 128.5 |
| small | view_project | 230.1 | 160.8 |
| small | encoder | 125.9 | 293.9 |
| small | adapters_write | 204.6 | 180.9 |
| small | serializer_4096 | 290.8 | 127.2 |
| small | round_trip | 633.5 | 58.4 |
| records | parser_events | 34,441.5 | 1,068.0 |
| records | parser_events_64 | 39,200.6 | 938.4 |
| records | cursor | 34,986.3 | 1,051.4 |
| records | view | 44,809.0 | 820.9 |
| records | view_fixed | 38,849.5 | 946.9 |
| records | cursor_by_hand | 48,368.6 | 760.5 |
| records | parse_into | 99,752.4 | 368.8 |
| records | wire_drive | 101,840.7 | 361.2 |
| records | view_project | 78,761.0 | 467.0 |
| records | encoder | 54,758.7 | 671.8 |
| records | adapters_write | 90,305.9 | 407.3 |
| records | serializer_4096 | 110,540.6 | 332.8 |
| records | round_trip | 216,248.6 | 170.1 |
| binary | parser_events | 41.9 | 6,260,752.2 |
| binary | parser_events_64 | 21,538.1 | 12,172.3 |
| binary | cursor | 42.5 | 6,168,682.4 |
| binary | view | 63.5 | 4,126,046.6 |
| binary | view_fixed | 47.1 | 5,568,585.4 |
| binary | parse_into | 3,116.7 | 84,118.3 |
| binary | wire_drive | 3,109.4 | 84,315.7 |
| binary | view_project | 3,103.1 | 84,485.5 |
| binary | encoder | 4,136.2 | 63,383.3 |
| binary | adapters_write | 3,972.9 | 65,989.1 |
| binary | serializer_4096 | 3,833.1 | 68,395.6 |
| binary | round_trip | 31,444.2 | 8,337.6 |

## Reading the numbers

- The binary rows of the event readers and views show that payloads are never
  scanned: the 256 KiB bin is one event and one index record, so the cost is
  that of five values whatever the payload size. The MB/s column of those rows
  only divides the input size by that constant time.
- Typed reading on records costs about twice the hand-written cursor loop
  (`parse_into` and `wire_drive` against `cursor_by_hand`). The typed paths also
  check UTF-8, closed records and duplicate keys, which the hand loop does not.
  Both Wire input paths cost the same, since both feed one `typed_reader`.
- Projection from a view is faster than direct typed parsing on records; the
  index is built once, then projection only navigates it.
- The Wire output traversal (`adapters_write`) costs about 65 % more than
  hand-written encoder calls on records, and the pull serializer adds about
  22 % to that for its packet and caller buffer.

## Unavailable

- Linux and WebAssembly timings: unavailable, not run for this revision; the
  Linux and Wasm lanes ran the tests, not this program.
- Allocation counts: unavailable, the program counts no allocations.
- Comparisons with other MessagePack libraries: out of scope here; the lead
  runs them outside the library's production dependencies.
