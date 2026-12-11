# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa core types (cpp/src/core/types.h): time and price as integers, so a replay gives the same answer everywhere.

    Timestamp  int, nanoseconds since 1970-01-01 00:00:00 UTC
    Price      int, ten-thousandths of a dollar (1 = $0.0001)
"""
K_NS_PER_SECOND = 1000000000
K_PRICE_SCALE = 10000   # Price units per dollar
