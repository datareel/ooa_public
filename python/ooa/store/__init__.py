# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.store: the chain store of the Python development version (port step 3; ooa_prod cpp/src/store/chain_store).

ooa_prod keeps quotes in a DataReel 7.5.2 gxDatabase with two gxBtree indexes (by contract and time, by time). The
Python version keeps the same records in SQLite with the same two orders, and answers the same queries with the
same results (parity gate store_cases.py): quote_at, underlying_at, chain_at, range, time_span, count, and the
replay source. The files differ (quotes.sqlite here, quotes.gxd there): a store is read by the version that wrote
it. Stored per record, as in ooa_prod: the symbol (padded OCC id, or "=TICKER"), the underlying (15 characters),
time, a sequence number, bid / ask / last, sizes, volume, open interest and the kind (not the live-only last size
and aggressor)."""
from .chain_store import ChainStore, DbReplaySource, import_source  # noqa: F401
