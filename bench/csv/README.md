# Native CSV benchmarks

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
bash run.sh /tmp/csv-check --check
bash run.sh /tmp/csv-bench run
```

Raw data and the checked summary go to `/tmp/csv-bench/results/csv/`.

## Inputs

A splitmix64 generator with seed `0x6373762D62656E63` ("csv-benc") builds
20,000 records of a described `item` (`std::string name`, `std::uint64_t
size`, `double ratio`, `std::string note`). The `plain` table needs no
quotes; in the `quoted` table 30% of the notes hold a comma and two quotes, so
those fields are quoted with doubled quotes. Both tables have a header and CRLF
line breaks: 1,202,413 and 1,395,309 bytes.

## Earlier CSV table

The earlier table below has no recorded build identifier. Keep it separate from
the dated run and from future measurements of the unified sources.

| Operation | plain MB/s | plain ns/row | quoted MB/s | quoted ns/row |
|---|---:|---:|---:|---:|
| `parser_events` | 696.1 | 86.4 | 614.7 | 113.5 |
| `parser_events_4k` | 628.6 | 95.6 | 585.4 | 119.2 |
| `cursor_native` | 594.2 | 101.2 | 570.7 | 122.2 |
| `cursor_wire_drive` | 509.9 | 117.9 | 481.8 | 144.8 |
| `view_index` | 530.8 | 113.3 | 550.1 | 126.8 |
| `view_fixed` | 584.2 | 102.9 | 577.6 | 120.8 |
| `parse_into` | 333.3 | 180.4 | 317.9 | 219.4 |
| `project` | 943.2 | 63.7 | 865.2 | 80.6 |
| `encoder_native` | 461.9 | 130.2 | 468.1 | 149.0 |
| `write_wire` | 420.3 | 143.0 | 432.8 | 161.2 |
| `serialize` | 365.0 | 164.7 | 389.4 | 179.2 |
| `serializer_4k` | 377.9 | 159.1 | 375.2 | 185.9 |
| `codecs_encode` | 260.6 | 230.7 | 269.8 | 258.6 |
| `round_trip` | 174.9 | 343.8 | 178.4 | 391.0 |

## Historical results

Apple M5 Max, macOS 27.0, Apple clang 21.0.0 (clang-2100.5.3.3), measured on
2026-12-19 after the review fixes. Each figure is the median of 7 batches of
at least 50 ms. The raw file is `results/apple-clang-21-m5max.csv`, the second
of three consecutive runs, which agreed within 13% for every operation. The
machine was shared with other work, so the figures carry that noise.

| Operation | plain MB/s | plain ns/row | quoted MB/s | quoted ns/row |
|---|---:|---:|---:|---:|
| `parser_events` | 441.4 | 136.2 | 453.5 | 153.8 |
| `parser_events_4k` | 408.7 | 147.1 | 390.5 | 178.7 |
| `cursor_native` | 411.3 | 146.2 | 413.8 | 168.6 |
| `cursor_wire_drive` | 351.5 | 171.0 | 373.0 | 187.0 |
| `view_index` | 381.7 | 157.5 | 408.7 | 170.7 |
| `view_fixed` | 401.9 | 149.6 | 385.6 | 180.9 |
| `parse_into` | 245.7 | 244.6 | 238.5 | 292.5 |
| `project` | 678.2 | 88.6 | 593.7 | 117.5 |
| `encoder_native` | 322.7 | 186.3 | 315.4 | 221.2 |
| `write_wire` | 287.5 | 209.1 | 309.0 | 225.8 |
| `serialize` | 262.3 | 229.2 | 266.2 | 262.1 |
| `serializer_4k` | 266.0 | 226.0 | 318.0 | 219.4 |
| `codecs_encode` | 183.3 | 328.0 | 217.4 | 320.9 |
| `round_trip` | 133.4 | 450.7 | 136.2 | 512.0 |

Linux (GCC 14, Clang 18), WebAssembly and Windows timings: `unavailable`;
they were not measured for this proposal.

## Reading the numbers

- The Wire cursor takes about 17% more time than the native cursor on the
  plain table (118 against 101 ns per row): it unescapes no field there, so the
  difference is the generic event and the pump.
- The typed paths do the conversions the native loops leave to the caller:
  `parse_into` converts two numbers per row and copies two strings, so it
  runs at about 333 MB/s against 696 MB/s for the bare events.
- `write_wire` takes 10% more time than `encoder_native` on the plain table
  and 8% more on the quoted one; `serialize` adds the serializer's packet.
- `codecs_encode` writes the table twice, once to count and once to store,
  as the Codecs contract asks.
