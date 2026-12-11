# The windows

OOA's C++ windows, built with wxWidgets 3.3 the way osa_prod builds its windows: the app launcher, the Manual
Trader, Portfolio, Vol Surface and AI Traders. Every window except AI Traders reads a running ooa engine through its
local API (127.0.0.1, default port 8787; [../reference/api.md](../reference/api.md)), so start one first:
`automate/ooa_engine.sh demo` or `automate/ooa_engine.sh live SPY,QQQ`. AI Traders reads the traders' folders.

Sources: `cpp/src/gui/` (one `.cpp` per window, `gui_common` for the API client, snapshots and the payoff chart,
`view_common` and `launcher_config.h` copied from osa_prod's `cpp/osamon` and `cpp/osa_launcher`).

## Options every window takes

| Option | Meaning |
|---|---|
| `--port=N` | the engine's API port (default `$OOA_API_PORT`, else 8787); not ooa_ai_traders |
| `--underlying=T` | the ticker to show first (Manual Trader, Vol Surface) |
| `--dir=DIR` | ooa_ai_traders only: the traders' folders (default `$OOA_DATA/traders`) |
| `--snapshot=FILE` | write the window to a PNG once it has its data, then exit (the headless check; [../developer.md](../developer.md#checking-a-window-headless)) |
| `--help` | the options |

When no engine answers, the windows say so in red ("the ooa engine is not answering on 127.0.0.1:8787") and keep
trying every few seconds.

## The launcher

![The launcher](../images/ooa_launcher.png)

`automate/ooa_launcher.sh` (or `cpp/bin/ooa_launcher`). One tile per app, in groups that share a colour. Click a tile
to start its app (detached: closing the launcher leaves it running); right-click for its log and command; hover for
its description. The dot on a tile is green while the app runs, grey when it can start, red when it cannot (hover
says why). Add, Edit config, Reload and Logs are under the tiles.

| Tile | Starts |
|---|---|
| TRADE | `cpp/bin/ooa_manual_trader` |
| PORT | `cpp/bin/ooa_portfolio` |
| VOL | `cpp/bin/ooa_vol_surface` |
| AI | `cpp/bin/ooa_ai_traders` |
| AIRUN | `automate/ooa_ai_traders.sh demo` (the example traders over the demo quotes) |
| AILIVE | `automate/ooa_ai_traders.sh live` (the enabled traders of `~/.config/ooa/traders.json`) |
| WEB | `xdg-open http://127.0.0.1:8787/` (the engine's web page) |
| DEMO | `automate/ooa_engine.sh demo` |
| LIVE | `automate/ooa_engine.sh live SPY,QQQ` |

The tiles come from `~/.config/ooa/ooa_prod_launcher.cfg`, written from `automate/ooa_launcher.example.cfg` on the
first run ([../reference/config.md](../reference/config.md#launcher-config)). Without a display:
`ooa_launcher --list` prints the apps and their state, `--check` exits 0 when every app can start. Each app's output
goes to `~/.cache/ooa_prod_launcher/<app>.log`.

## Manual Trader

![The Manual Trader with a bull call spread previewed](../images/ooa_manual_trader.png)

`cpp/bin/ooa_manual_trader [--port=N] [--underlying=T]`. The account line across the top (equity, cash, buying
power, realized, unrealized, fees; for a margin account the initial requirement, excess and a MARGIN CALL flag);
the chain on the left, the ticket on the right, working orders, positions and activity below. Refreshes every 2
seconds (the chain every 6).

| Part | What it shows / does |
|---|---|
| Chain | Underlying (type a ticker, Enter), Expiry, the spot; per strike the call and put bid, ask, size (bid x ask), volume, open interest, IV and delta. Click a **bid** to sell or an **ask** to buy: the contract becomes a ticket leg (BTO / STO, or BTC / STC against a position you hold) |
| Ticket | the legs (Flip side, Remove leg, Clear), a template and **Build at selected strike**, Quantity, Type (market, limit, stop, stop_limit), Limit (for a combo the net per share: a debit positive, a credit negative), Stop, Time in force (DAY, GTC) |
| Preview | what the order would do, without placing it: accepted or the reason it would be rejected, each leg's estimated fill at the bid or ask, the net, fees, cash change, buying power and requirement before and after, the book's Greeks after (and before), max profit / loss (or unlimited) and breakevens; the payoff chart at the first expiry |
| Submit... | enabled after a successful preview of the same ticket; asks to confirm, then sends the order |
| Working orders | open orders; **Cancel order**; **Modify...** (a new limit and / or total quantity: the engine cancels and replaces it) |
| Positions | instrument, quantity, basis, mark and its source, value, unrealized; **Close position (to ticket)** puts the closing order in the ticket and previews it |
| Activity | the journal's recent events (order, accepted, fill, cancelled, expired, ...) with their details |

Workflows (single leg, spreads, modifying, closing): [manual_trading.md](manual_trading.md).

## Portfolio

![Portfolio: positions and Greeks](../images/ooa_portfolio.png)

`cpp/bin/ooa_portfolio [--port=N]`. Read only; refreshes every 3 seconds.

| Part | What it shows |
|---|---|
| Cards | equity, cash, buying power, realized, unrealized, fees, the book's delta (in shares) and theta per day |
| Positions and Greeks | each position's quantity, IV (from its mark), delta, gamma, theta per day, vega per vol point (all for the whole position), mark, value, unrealized; a Book total row |
| Daily P&L | equity at each close as a line, and per day equity, the day's P&L, realized, unrealized, fees |
| Attribution since the close | each position's P&L since the last close split into delta, gamma, vega, theta, other (rho, vanna, volga) and the residual ([../models.md](../models.md)) |
| Book payoff | the whole book's P&L at its first expiry, with the price marked |

## Vol Surface

![Vol Surface and what-if](../images/ooa_vol_surface.png)

`cpp/bin/ooa_vol_surface [--port=N] [--underlying=T]`. Read only; refreshes every 10 seconds.

- The smile chart: implied vol by strike, one line per expiry (the out-of-the-money side of each strike), with the
  calendar arbitrage check in the title.
- The what-if grid: the book's P&L for spot shifts of -10, -5, -2, 0, +2, +5, +10 percent (rows) and vol shifts of
  -10, -5, 0, +5, +10 points (columns), **days forward** set by the spin control.

## AI Traders

![AI Traders: scoreboard, decisions, playbook](../images/ooa_ai_traders.png)

`cpp/bin/ooa_ai_traders [--dir=DIR]`. Reads the traders' folders every 5 seconds ([../ai_traders.md](../ai_traders.md)).

| Part | What it shows / does |
|---|---|
| Scoreboard | per trader, best net first: equity, P&L, win %, wins / losses, max drawdown, fill cost, AI cost, net after AI, runs, refused entries, status (active or killed: reason) |
| Decisions | the selected trader's runs, newest first: each entry (quantity and legs) with its outcome (filled, accepted, refused, rejected) and why, or "(no entries)" with the plan's reason; exits |
| Playbook | the selected trader's playbook.md |
| Kill... | asks for a reason and writes the trader's KILL file: no more runs and no new entries; open positions are still managed |
| Resume | removes the KILL file |

## The Tk versions (the Python development version)

ooa_public has the same five windows in Tk (python/ooa/gui, port step 6c, 12/04/2026), as osa_public and
oca_public have theirs. They show the same columns, number formats, charts and actions as the C++ windows and talk
to the same API, so they work with either engine (`ooa run --api-port` or `python3 -m ooa.trading.run
--api-port`):

| Window | Command (from ooa_public/python) |
|---|---|
| Launcher | `python3 -m ooa.gui.launcher` (config ~/.config/ooa/ooa_public_launcher.cfg, from automate/ooa_launcher.example.cfg) |
| Manual Trader | `python3 -m ooa.gui.manual_trader [--port=N] [--underlying=T]` |
| Portfolio | `python3 -m ooa.gui.portfolio [--port=N]` |
| Vol Surface | `python3 -m ooa.gui.vol_surface [--port=N] [--underlying=T]` |
| AI Traders | `python3 -m ooa.gui.ai_traders [--dir=DIR]` |

Each also takes `--snapshot=FILE` (a PNG once its data is in, then exit) and `--dump` (what it shows, as text, with
no display: the Manual Trader, Portfolio and Vol Surface dumps are identical against the C++ and the Python
engines on the same replay). Headless snapshots: run the window inside `mutter --headless --wayland` (Xwayland);
start one GTK X11 window first (any C++ window with `GDK_BACKEND=x11 --snapshot`), or the first X grab fails.

## The web page

The engine also serves `cpp/web/index.html` when started with `--web` (the engine scripts do): account cards,
positions, the chain with IV and the smile, the what-if grid and the orders, refreshed every 5 seconds. It is read
only. Open `http://127.0.0.1:8787/` (add `?u=SYN` to pick the ticker).
