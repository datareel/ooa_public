# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""Replays for the AI traders (port of cpp/src/agents/trader_runner run_traders_replay): each enabled trader gets its
own session over the same data, in its own folder (journal.jsonl and the trader's files)."""
import os
import shutil
from dataclasses import dataclass, field
from typing import List

from ..trading.session import INT64_MAX, Session, SessionConfig
from .ai_trader import AiTrader


@dataclass
class TraderRunResult:
    name: str = ''
    ran: bool = False
    events: int = 0
    violations: List[str] = field(default_factory=list)


def run_traders_replay(traders, make_source, base, out_dir, prompt, until=INT64_MAX):
    out = []
    for t in traders:
        r = TraderRunResult(t.name)
        if not t.enabled:
            out.append(r)
            continue
        folder = os.path.join(out_dir, t.name)
        os.makedirs(folder, exist_ok=True)
        # A replay starts the run's records afresh (the playbook and lessons carry over: what the trader learned)
        for f in ('decisions.jsonl', 'costs.jsonl', 'runs.log'):
            try:
                os.remove(os.path.join(folder, f))
            except OSError:
                pass
        shutil.rmtree(os.path.join(folder, 'context'), ignore_errors=True)
        src = make_source()
        first = src.next() if src is not None else None
        if first is None:
            out.append(r)
            continue
        src = make_source()   # forward only: start again for the session
        cfg = SessionConfig(starting_cash=t.starting_cash, account_type=t.account_type, fees=base.fees, fill=base.fill,
                            model_vol=base.model_vol, rate=base.rate, check_invariants=base.check_invariants,
                            early=base.early, dividends=base.dividends)
        with open(os.path.join(folder, 'journal.jsonl'), 'w') as journal:
            s = Session(cfg, journal, first.ts)
            trader = AiTrader(t, folder, prompt)
            trader.attach(s)
            s.run(src, until)
        r.ran, r.events, r.violations = True, s.events, list(s.violations)
        out.append(r)
    return out
