# src/marketdata

`market_data.h`: `MarketRecord` (an option quote or an underlying print) and `MarketDataSource`: `CsvReplaySource` (format in the header), `SyntheticSource` (seeded random walk, BSM-priced quotes, platform-independent RNG), `VectorSource`. Keys come from the environment only and are never logged or printed.

`alpaca.h`: the live Alpaca OPRA snapshot source (DataReel HTTPS client, ThreadPool poller, aggressor tags; keys from the environment only). `oi_import.h`: open interest from JSON (python/ooa_oi/yahoo_oi_dump.py writes it).

## Docs

- ooa_public `docs/reference/data_formats.md`
- [operations.md](../../../docs/operations.md)
