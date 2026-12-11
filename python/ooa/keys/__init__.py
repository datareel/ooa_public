# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""OOA's encrypted key store (port of cpp/src/keys): EPDB through epdb_auth_tool (keystore), the database password
from a KMS, a vault or a command (unlock), where every key comes from (key_source), and `python3 -m ooa.keys`
(the twin of `ooa keys`). No key is ever kept in a plain text file; no live trading key is ever accepted.
"""
