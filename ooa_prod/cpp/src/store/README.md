# src/store

`chain_store.h`: quotes and prints on DataReel 7.5.2: `quotes.gxd` (gxDatabase, fixed records), `by_contract.btx` (gxBtree keyed by padded OCC id or `=ticker`, time, seq) and `by_time.btx` (time, seq). `import_source()` imports any source; `DbReplaySource` replays in time order. Query: `quote_at`, `underlying_at`, `chain_at`, `range`, `time_span`.

`quote_recorder.h`: the live cores host's recorder: one sample a minute into a chain store per US Eastern day (`$OOA_DATA/db/<day>/`; [cores.md](../../../docs/cores.md)).

## Docs

- ooa_public `docs/reference/data_formats.md`
