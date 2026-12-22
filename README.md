# WebCPP Data Formats

Read and write Bencode, CBOR, MessagePack, BSON, UBJSON and CSV in C++23.
Each format has its own grammar, limits, errors and B2 target. WebCPP Wire
shares record schemas and streaming operations. WebCPP Codecs handles
complete value conversions.

## Choose an entry point

| Format | Header | B2 target | Example |
| --- | --- | --- | --- |
| [Bencode](doc/bencode/guide.adoc) | `<webcpp/data_formats/bencode.hpp>` | `/webcpp/data_formats//bencode` | [Complete values](example/bencode/codecs.cpp) |
| [CBOR](doc/cbor/guide.adoc) | `<webcpp/data_formats/cbor.hpp>` | `/webcpp/data_formats//cbor` | [Mapped records](example/cbor/wire.cpp) |
| [MessagePack](doc/message_pack/guide.adoc) | `<webcpp/data_formats/message_pack.hpp>` | `/webcpp/data_formats//message_pack` | [Complete values](example/message_pack/codecs.cpp) |
| [BSON](doc/bson/guide.adoc) | `<webcpp/data_formats/bson.hpp>` | `/webcpp/data_formats//bson` | [Complete values](example/bson/codecs.cpp) |
| [UBJSON](doc/ubjson/guide.adoc) | `<webcpp/data_formats/ubjson.hpp>` | `/webcpp/data_formats//ubjson` | [Complete values](example/ubjson/codecs.cpp) |
| [CSV](doc/csv/guide.adoc) | `<webcpp/data_formats/csv.hpp>` | `/webcpp/data_formats//csv` | [Complete values](example/csv/codecs.cpp) |

For complete conversions, select the target ending in `_codecs` and
include the format's `codecs.hpp`. For example, a program writing a CSV
table uses `/webcpp/data_formats//csv_codecs` with
`<webcpp/data_formats/csv/codecs.hpp>` and a
`webcpp::data_formats::csv::format`. The [CSV program](example/csv/codecs.cpp)
selects boolean spellings and checks the round trip.

Use `webcpp::codecs::encode` to produce bytes or text, `decode<T>` to
obtain a fresh value, and `decode_into` for a supported existing
destination. A failed direct decode can leave partial output. Check the
result before publishing the destination. For described CBOR records,
combine the `cbor_wire` and `cbor_codecs` targets as shown in the
[CBOR guide](doc/cbor/wire.adoc).

The optional `bson_extended_json` target reads MongoDB Extended JSON
through `<webcpp/data_formats/bson/extended_json.hpp>`. See the
[BSON guide](doc/bson/extended-json.adoc) for Decimal128 text handling.

## Build in WebCPP

Place this library at `libs/data_formats` in a WebCPP checkout configured
for C++23 and Boost 1.93.0. Check out Config, Wire, Codecs, Secure and
Document for the full test and documentation builds. Run from the
superproject root.

```sh
b2 -a libs/data_formats/example/csv//csv_quick_start.output
b2 -a exception-handling=on,off libs/data_formats/test libs/data_formats/example
b2 -a exception-handling=on libs/data_formats/doc
```

The [guide](doc/data_formats.adoc) covers input lifetimes, storage,
validation and failure handling. The documentation build writes the
guide and generated API reference to `doc/html/index.html`.

## Check the CBOR component

From the superproject root, set `BOOST_ROOT` to the Boost 1.93.0 source
directory and `CXX` to a Clang compiler with sanitizer and libFuzzer
runtimes. Use a new output directory for each fuzz run.

```sh
tools=libs/data_formats/tools
python3 -B "$tools/import_corpus.py" --check
python3 -B "$tools/verify_cbor.py" --webcpp . --boost "$BOOST_ROOT" --compiler "$CXX" --sanitize corpus wire_robustness allocation
python3 -B "$tools/fuzz_cbor.py" --webcpp . --boost "$BOOST_ROOT" --compiler "$CXX" --output "$PWD/bin/cbor-smoke" --runs 512
```

Repeat the two compiler commands with `--no-exceptions`. The verification
command also accepts `all`. The five fuzz targets cover readers, semantics,
encoder state, DOM adapters and Wire. A sanitizer report fails the command
even if the child process exits successfully.

For the Emscripten browser tests set `CHROME` and `FIREFOX` to the
Playwright-compatible executables selected by CI. Use absolute paths.
Run `b2 toolset=emscripten libs/data_formats/test/browser//browser`
to check Node, Chromium and Firefox with exceptions enabled and disabled.

Distributed under the [Boost Software License 1.0](LICENSE_1_0.txt).
The [BSON test corpus](test/bson/external/bson-corpus/) and
[CBOR fixtures](test/cbor/external/) retain their own notices.
