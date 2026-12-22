# MongoDB BSON corpus

The JSON files of this directory are the BSON corpus of the MongoDB specifications, imported
unchanged for the test `bson_corpus` (`test/bson/corpus.cpp`). They are not covered by the Boost Software
License of this library: they keep their own licence, below.

## Provenance

| Item | Value |
|---|---|
| Repository | https://github.com/mongodb/specifications |
| Directory | `source/bson-corpus/tests` |
| Commit | `49d9ac24315a5d4b3d0ab367bdc42b4374dd5e6d` (8 December 2026) |
| Licence | Creative Commons Attribution-NonCommercial-ShareAlike 3.0 United States (CC BY-NC-SA 3.0 US), https://creativecommons.org/licenses/by-nc-sa/3.0/us/ |
| Licence text | [LICENSE.md](LICENSE.md), the repository's `LICENSE.md` at the same commit |
| Description | `source/bson-corpus/bson-corpus.md` of the same repository |

The upstream README states that all the specifications of the repository are available under
that licence. The specification that describes the corpus, and how its cases are to be read, is
`source/bson-corpus/bson-corpus.md` at the same commit; it is not imported.

## Files

Every `*.json` file of `source/bson-corpus/tests` at that commit, 31 files. The directory's other
file, the Perl script `bsonview`, is not imported. The counts are the entries of each file's
`valid`, `decodeErrors` and `parseErrors` arrays.

| File | valid | decodeErrors | parseErrors |
|---|---:|---:|---:|
| `array.json` | 5 | 3 | 0 |
| `binary.json` | 20 | 5 | 5 |
| `boolean.json` | 2 | 2 | 0 |
| `code.json` | 6 | 7 | 0 |
| `code_w_scope.json` | 5 | 11 | 0 |
| `datetime.json` | 5 | 1 | 0 |
| `dbpointer.json` | 3 | 6 | 0 |
| `dbref.json` | 12 | 0 | 0 |
| `decimal128-1.json` | 60 | 0 | 0 |
| `decimal128-2.json` | 157 | 0 | 0 |
| `decimal128-3.json` | 308 | 0 | 0 |
| `decimal128-4.json` | 13 | 0 | 20 |
| `decimal128-5.json` | 67 | 0 | 0 |
| `decimal128-6.json` | 0 | 0 | 31 |
| `decimal128-7.json` | 0 | 0 | 80 |
| `document.json` | 7 | 4 | 0 |
| `double.json` | 12 | 1 | 0 |
| `int32.json` | 5 | 1 | 0 |
| `int64.json` | 5 | 1 | 0 |
| `maxkey.json` | 1 | 0 | 0 |
| `minkey.json` | 1 | 0 | 0 |
| `multi-type-deprecated.json` | 1 | 0 | 0 |
| `multi-type.json` | 1 | 0 | 0 |
| `null.json` | 1 | 0 | 0 |
| `oid.json` | 3 | 1 | 0 |
| `regex.json` | 9 | 2 | 0 |
| `string.json` | 7 | 7 | 0 |
| `symbol.json` | 6 | 7 | 0 |
| `timestamp.json` | 4 | 1 | 0 |
| `top.json` | 4 | 15 | 44 |
| `undefined.json` | 1 | 0 | 0 |
| Total | 731 | 75 | 180 |

## Adaptation

None. Each file is byte for byte the upstream file: its Git blob identifier equals the one of
the same path at the commit above, which `git hash-object` shows for any of them.
The library's `.gitattributes` marks the imported files `-text`, so Git never rewrites their line
endings. To update the corpus, copy the files of a newer upstream commit unchanged and
record that commit, the counts and any change of licence here.

## How the tests use it

The `bson_corpus` test reads this directory by default. Its first argument
or the environment variable `WEBCPP_DATA_FORMATS_BSON_CORPUS` selects a
different directory. The browser runner embeds all 31 JSON files at the
path compiled into the test. The WASI runner grants access to the directory.

The test checks 731 valid cases and 75 binary decoding errors through the
parser, cursor and views. It checks 731 canonical, 325 degenerate, 27 relaxed
and 11 converted Extended JSON spellings. All 180 text errors must be
rejected. The Decimal128 parser handles 131 and the Extended JSON adapter
handles the remaining 49.

## Decision

The owner decided on 19 December 2026 that the MongoDB BSON corpus may be committed in the bson
library's tests, here, with its licence file and this record. It replaces the earlier rule that
read the corpus only from a directory outside the tree. The rest of the library stays under the
Boost Software License 1.0; its own fixtures are written from the BSON specification, not from
the corpus (design decision D12).
