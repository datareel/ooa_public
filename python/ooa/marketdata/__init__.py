# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.marketdata: the Python port of ooa_prod's cpp/src/marketdata (port step 3): market records and their CSV,
the replay sources, the seeded synthetic generator, Alpaca snapshot parsing and open interest imports. Parity gate:
python/ooa/parity/marketdata_cases.py against cpp/parity/ooa_marketdata_parity.cpp."""
from .records import (MarketRecord, OPTION, UNDERLYING, csv_header, parse_csv_record, CsvReplaySource,  # noqa: F401
                      VectorSource, read_all)
from .synthetic import SplitMix64, SyntheticConfig, SyntheticSource  # noqa: F401
from .alpaca_parse import aggressor_side, parse_option_snapshots, parse_stock_snapshot, strike_window  # noqa: F401
from .oi_import import parse_open_interest, load_open_interest, load_osa_chain_open_interest  # noqa: F401
