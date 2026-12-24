# Quick start

From a fresh build ([install.md](install.md)) to a virtual trade and an AI traders run in a few minutes. Every
command below was run as written; the outputs are trimmed copies of what it printed.

## 1. Start a demo engine

The windows and the web page talk to a running ooa engine over its local API. The demo engine is a held replay of
synthetic quotes (underlying `SYN`, expiries 2026-12-11, 2026-12-18 and 2027-01-15, strikes 85 to 115) with a few
sample positions in a virtual margin account:

    automate/ooa_engine.sh demo
    API on http://127.0.0.1:8787/

It writes `$OOA_DATA/demo/` (default `~/ooa_data/demo/`): `quotes.csv`, `orders.csv` (the sample positions) and
`journal.jsonl`. It stays up until Ctrl-C. A different port: `automate/ooa_engine.sh demo 8799`, then give the
windows `--port=8799` (or set `OOA_API_PORT`).

## 2. Open the launcher

    automate/ooa_launcher.sh

![The OOA launcher](images/ooa_launcher.png)

Click a tile to start its app (more in [guides/windows.md](guides/windows.md#the-launcher)). With the GNOME entries
installed (`automate/ooa_desktop_files.sh --install`), "OOA Apps" is also in the Activities menu.

## 3. A first manual trade

Click **TRADE** (the Manual Trader), type `SYN` in Underlying and press Enter. Then:

1. Click the **C ask** of the 100 strike: the ticket gets `BTO SYN261218C00100000` with the ask as its limit.
2. Click **Preview**: the estimated fill at the ask, the fee, cash, buying power and margin before and after, the
   book's Greeks after the trade, the max profit / loss and the payoff chart.
3. Click **Submit...** and confirm. The order goes to the engine's order manager and fills at the ask; it shows in
   the Activity tab and the account line.

The same through the API, as the window does it:

    curl -s -X POST http://127.0.0.1:8787/api/preview -d '{"intent":"BTO","symbol":"SYN261218C00100000","qty":1}'
    {"ok": true, "reason": "", "legs": [{"symbol": "SYN261218C00100000", "intent": "BTO", "qty": 1, "price": 1.45, "bid": 1.39, "ask": 1.45}], "net": 1.45, "fees": 0.65, "cash_change": -145.65, ...}

    curl -s -X POST http://127.0.0.1:8787/api/order -d '{"intent":"BTO","symbol":"SYN261218C00100000","qty":1}'
    {"order_id": 4, "state": "filled", "reason": "", "filled": 1, "average_price": 1.45}

A spread: select the 100 strike, pick **Vertical call (bull)**, click **Build at selected strike**, then Preview and
Submit ([guides/manual_trading.md](guides/manual_trading.md)).

## 4. The AI traders demo

    automate/ooa_ai_traders.sh demo

It runs the example traders (`automate/ooa_traders.example.json`: three stub models, no AI cost; the AI and
fixed-rules presets in it are off) over the demo quotes, each in its own virtual account under `$OOA_DATA/traders/`, and prints the
scoreboard:

    trader                   equity        pnl     win%    w/l   drawdown  fill cost   ai cost        net  runs refused  status
    stub_directional        99791.1     -208.9    33.3%   1/2       221.1       14.9      0.00    -208.90    55       0  active
    stub_naked_guard         100000          0     0.0%   0/0           0          0      0.00       0.00    10      10  active
    stub_premium           100013.4       13.4    50.0%   2/2        1.48        4.6      0.00      13.40    25       0  active

`stub_naked_guard` proposes naked short puts on purpose: its risk gate refuses every one. Click **AI** in the
launcher to see the scoreboard, each trader's decisions and its playbook ([ai_traders.md](ai_traders.md)).

## 5. Without the windows

The same engine from the command line ([cli.md](cli.md)):

    ooa=cpp/bin/ooa
    $ooa synth --out /tmp/syn.csv --days 5 --seed 3
    $ooa import --csv /tmp/syn.csv --db /tmp/ooadb
    $ooa order --orders /tmp/o.csv 2026-12-07T10:00 BTO SYN261211C00100000 2 --decision "why=first trade"
    $ooa run --data db:/tmp/ooadb --orders /tmp/o.csv --journal /tmp/j.jsonl --account margin
    $ooa report --journal /tmp/j.jsonl

## Next

- Live quotes instead of the demo: [operations.md](operations.md#live-mode)
- What every journal line means: [reference/journal.md](reference/journal.md)
- How fills, margin and expiry work: [models.md](models.md)
