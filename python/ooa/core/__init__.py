# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.core: the Python port of ooa_prod's cpp/src/core (types, OCC symbols, contracts, calendar, clock, event queue).

Port step 2 of docs/DEVELOPMENT_MODEL.md (step 1 was ooa.pricing). The parity gate (automate/tests/run_ooa_parity_tests.sh,
python/ooa/parity/core_cases.py) runs the same cases through ooa_prod's C++ and this code: every answer is a string or
an integer, so they must be byte-equal.
"""
from .types import K_NS_PER_SECOND, K_PRICE_SCALE  # noqa: F401
from .occ import Date, OptionRight, OccSymbol, valid_date, parse_occ  # noqa: F401
from .calendar import (days_from_civil, civil_from_days, weekday, add_days, eastern_dst, eastern_to_utc,  # noqa: F401
                       utc_to_eastern_date, eastern_iso, parse_time, date_text, parse_date)
from .contract import (Contract, ExerciseStyle, Settlement, SettlementTime, default_contract)  # noqa: F401
from .clock import SimClock  # noqa: F401
from .event_queue import (QuoteUpdate, Side, OrderLegSpec, OrderSubmit, Timer, UnderlyingQuote, EventType,  # noqa: F401
                          Event, EventQueue, run_events)
