# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.agents: the AI options traders (port step 5c of ooa_prod cpp/src/agents): model backends (ai_model), the
trader and its risk gate (ai_trader), the scoreboard, replays (trader_runner) and `python3 -m ooa.agents.traders`.
JSON is written the way the C++ writes it (njson). Parity gate: python/ooa/parity/traders_cases.py."""
