# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.portfolio: the ledger (double entry, FIFO lots) and Reg T strategy-based margin (ooa_prod cpp/src/portfolio;
port step 4a); model value, Greek attribution and what-if (analytics.py, step 5a). Parity gates:
python/ooa/parity/portfolio_cases.py and analytics_cases.py."""
from .ledger import Ledger, Lot, Posting, Transaction, TradeResult  # noqa: F401
from .margin import (MarginInputs, MarginLine, MarginPosition, MarginResult, broad_index_root, compute_margin,  # noqa: F401
                     margin_underlying, naked_requirement_per_share)
from .analytics import (Attribution, MarketState, ModelPosition, Scenario, ScenarioResult, attribute,  # noqa: F401
                        model_value, what_if)
