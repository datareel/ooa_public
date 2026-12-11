# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa.gui: the Tk versions of ooa_prod's C++ windows (port step 6c), as osa_public / oca_public have theirs:
launcher, Manual Trader, Portfolio and P&L, Vol Surface and What-if, AI Traders. Each window's data side (the rows
and text it shows) is plain Python with a --dump option that prints it without a display; the C++ windows' layouts,
columns, number formats and actions are kept."""
