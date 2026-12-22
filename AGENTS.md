# Working on Data Formats

Read the superproject's [AGENTS.md](../../AGENTS.md) and
[CODING-GUIDELINES.md](../../CODING-GUIDELINES.md). Use C++23 and Boost 1.93.

- Keep each grammar in one resumable recognizer. Share it among push parsing,
  the cursor, typed reads and borrowed views.
- Keep the base header free of component imports. A component's native target
  must work without Codecs or any sibling component.
- Use the optional Codecs adapter for complete value conversions. Keep names
  and customizations in the actual component namespace.
- Test allocation refusal, input splits, view lifetimes, exact output and
  failure recovery with exceptions on and off. Exercise shared contracts in
  the separate Wire conformance suite.
- Regenerate CBOR fixtures with `python3 -B tools/import_corpus.py` and verify
  with `--check`. Preserve upstream data and its original licenses.
