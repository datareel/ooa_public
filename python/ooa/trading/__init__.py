# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.trading: orders, the fee schedule and the fill simulator (port step 4b of ooa_prod cpp/src/trading/orders);
and the session engine (step 4c, session.py; `python3 -m ooa.trading.run` = ooa_prod's `ooa run`). Parity gates:
python/ooa/parity/orders_cases.py and session_cases.py (byte-identical journals). Step 5a: restart recovery
(recovery.py, `python3 -m ooa.trading.recovery`) and the run report (report.py, `python3 -m ooa.trading.report`), gate recovery_cases.py; import them from their modules. Step 5b: the strategy hook and the
flow strategy (strategy.py), the ticket payoff (ticket.py), the session's preview / replace / model book / Greeks /
restore; gate session_extra_cases.py."""
from .orders import (FeeSchedule, FillConfig, FillDecision, ComboFill, Order, OrderLeg, OrderState, OrderType,  # noqa: F401
                     Intent, is_open, combo_payoff_range, liquidity_floor, parse_intent, side_of, simulate_combo, simulate_fill,
                     stop_triggered, working)
from .session import (AccountSummary, BookGreeks, OrderPreview, PreviewLeg, DividendEvent, EarlyAssignmentConfig, Journal, Mark, PositionView, Session,  # noqa: F401,E402
                      SessionConfig, load_orders_csv)
