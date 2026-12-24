# The shared options feed

**Who reads it today (OSA since 12/19/2026):** OSA reads the unusual options activity
(`activity/<day>/<SYM>.json`) as its options lean, and `latest.json` in its readiness and feed checks. It writes no request
files; the ones left in `requests/` are from its earlier traders, too old to be used.

One live options fetcher for OOA and OSA (the owner, 12/03/2026: "As long as we are not duplicating data feed we
are ok"; "proceed with recommended"). OOA's cores host polls Alpaca's option snapshots (OPRA) for its underlyings
every few seconds; it writes every complete poll to files that OSA (or anything else on the node) reads instead of
calling Alpaca itself. Other programs add the tickers they need with a request file.

Sources: `AlpacaLiveSource::share` in `cpp/src/marketdata/alpaca.cpp`, `polled` in `cores_host`
(`cpp/src/api/ooa_cli.cpp`). Tests: `alpaca_poller_writes_the_shared_options_feed`, `alpaca_poller_takes_prices_from_osa_bars`.

## Where

`$OOA_DATA/feed/options/` (default `~/ooa_data/feed/options/`; `ooa cores host --shared-feed DIR`, `off` for none).

| Path | What it is |
|---|---|
| `<YYYY-MM-DD>/<SYM>.json` | the latest complete poll of SYM (US Eastern day folders; the last 5 days are kept) |
| `latest.json` | `{"schema": "ooa_shared_options_latest/1", "day", "poll_seconds", "underlyings": {"SYM": epoch, ...}}` |
| `requests/*.txt` | tickers other programs want polled: one per line, `#` comments; one file per program. Rewrite the file to keep asking: a file not rewritten for 45 minutes (`--request-ttl-min`) is dropped |

Both JSON files are written to a temporary name and renamed, so a reader never sees half a file.

## `<SYM>.json`

    {"schema": "ooa_shared_options/1", "underlying": "SPY", "epoch": 1796400000, "time": "2026-12-04T10:05:00",
     "feed": "opra", "expiration_date_lte": "2027-01-03", "pages": 4, "contracts": 3638,
     "strike_pct": 15, "underlying_price": 737.94, "strike_price_gte": 627.24, "strike_price_lte": 848.64,
     "snapshots": { "SPY261204C00600000": {...}, ... }}

**Near-the-money strikes only (12/03/2026, personal: "keep the data calls to a min").** Each poll asks Alpaca only for
the strikes within +/- `strike_pct` (default 15, `ooa cores host --strike-pct N`, `0` = every strike) of the
underlying's price that same poll, so the window moves with the market. `strike_price_gte` / `strike_price_lte` are
the bounds actually asked for (rounded outward to the cent) and `underlying_price` the price they came from. When the
poll had no price for the name, all three are `null` and the file holds every strike. The window is widened to every strike
the OOA cores hold on that name (an open leg keeps its quote, mark and exits however far the price moves), so the
bounds can be wider than `strike_pct`. **OSA's readers get only this
window:** a strike outside it (a far wing, a deep ITM call) is not in the file; ask Alpaca yourself for those.

`snapshots` is Alpaca's `GET /v1beta1/options/snapshots/{underlying}` answer (`feed`, `limit=1000`,
`expiration_date_lte` = today + 30 days, `strike_price_gte` / `strike_price_lte` as above), the `snapshots` objects
of every page merged, unchanged: each contract's
`latestQuote` (`bp`, `ap`, `bs`, `as`, `t`), `latestTrade`, `greeks` and `impliedVolatility` as Alpaca sends them,
so a parser of that API reads it as is. A poll that failed part way is not written (the previous file stays).
`epoch` is when the poll started (Unix seconds).

## Reading it (OSA)

**12/03/2026, the earlier OSA:** its three option callers (the level map, the market reader's `news_options`, the news check) did **not** use the
request files or the quotes in this feed (personal 12/03/2026, after a review of the numbers). Why:

- **More calls, not fewer.** OSA's news check calls Alpaca's option snapshots on demand, when a news item is checked:
  254 checks on 12 names on 12/01, 349 on 19 names on 12/02 (about 300-700 calls a day), on small names the OOA
  cores do not poll. A request file would make the host poll each of those names every 15 seconds all session (about
  1,600 polls a name a day), tens of thousands of calls instead of hundreds.
- **The window is too narrow for them.** The news check sums call / put volume over every strike (near the money is
  +/- 10%), `news_options` returns every strike of the nearest expiries, and the level map keeps walls within
  +/- 25%. The feed holds +/- `strike_pct` (15%), so they would call Alpaca anyway.
- **Hours.** The level map runs at 20:45 and 09:20, outside the host's 9:30 AM to 4:15 PM ET, and uses Alpaca only
  when Yahoo fails.

Request files are for a caller that needs a name **repeatedly and live during the session**, within the window; an
on-demand or once-a-day read should call Alpaca itself.

**Unusual options activity is not covered by this decision (personal 12/03: "OOA is going to supply OSA unusual options
activity").** OSA reads OOA's activity files, read only: `activity/<YYYY-MM-DD ET>/<SYM>.json` and
`activity_latest.json` (flags including `otm_call_buying`). That costs no Alpaca call: OOA computes them from the
polls it already makes. They cover only the names the host polls (the OOA cores' own) and the +/- `strike_pct`
window (plus the strikes the cores hold), so far OTM contracts outside it are not counted. A core's own far options
(`far_chain`) are not in the feed or the activity either.

For a reader that needs the quotes:

1. Write the ticker into your request file (`requests/<caller>.txt`); the host adds it within its rescan
   (5 seconds) and polls it from then on, until the line is removed.
2. Read `<today ET>/<SYM>.json`; use it when `epoch` is recent enough for you (the host polls every 15 seconds; a
   full pass over many names takes longer, see `latest.json`).
3. Fall back to your own Alpaca call only when the file is missing or stale: outside the host's hours (the OOA process
   manager runs it 9:30 AM to 4:15 PM ET on market days), before the first poll of a newly requested name, or
   when the host is down. Expirations beyond 30 days and strikes outside +/- `strike_pct` are not in the feed.

## Limits

The host polls at most 80 underlyings: the running cores' own underlyings first (up to 40), then the requested names
in file name order. Underlying prices come from OSA's live bar feed (`market/feed/<day>/bars.jsonl`) when OSA streams
the name, so the host makes no second stock price call. The names OSA does not stream get their price from one
multi-symbol call per poll (`GET /v2/stocks/snapshots?symbols=A,B,...`, up to 100 names a call); if Alpaca refuses
that batch as a whole, each of its names is asked on its own that poll. The host's exit line counts the calls
(`calls: stock N, option pages N`).

Calls per poll: one stock call (none when OSA streams every name), plus the option snapshot pages of each name
(1000 contracts a page). Measured 12/03/2026 after the close (expirations within 30 days): SPY 6 pages / 5092
contracts for every strike, 4 / 3638 at +/- 15%, 4 / 3118 at 10%, 2 / 1926 at 5%; QQQ 6 / 5844, 4 / 3790, 4 / 3030,
2 / 1760. The daily expirations make the index ETFs the large ones; a single stock usually fits in one page.

## The request cycle (12/03/2026)

A requested name that is not one of the cores' own is polled on a slower cycle, for its unusual options activity
(personal 12/03: "OOA is going to supply OSA unusual options activity"):

- **Every 240 seconds** (`--request-poll-seconds`), not every 15: a poll stays inside the activity's 5 minute burst
  window, so `volume_5m` and the burst test still work. No option or stock call is made for it in between.
- **Every strike** (`--request-strike-pct 0`; N: +/- N%): the activity flags read the whole chain's call / put
  volume and the OTM calls (`otm_call_buying`).
- **Same files:** `<day>/<SYM>.json` (with `"cycle": "request"` and `strike_pct` null when unfiltered) and the
  activity files. A name that is also a core's own stays on the core cycle (15 s, the strike window).
- **Dropped when stale:** a request file not rewritten for 45 minutes (`--request-ttl-min`) is ignored, so a caller
  that stopped asking costs nothing. The 80-name limit and the host's hours (9:30 AM to 4:15 PM ET) still apply.
- **Cost:** a small cap is usually one page of every strike, so 10 requested names cost about 10 x 15 = 150 option
  calls an hour (plus their stock prices when OSA does not stream them, one batched call), against 2,400 an hour on
  the core cycle. The host's exit line counts the skipped request polls.

## Unusual options activity (back to OSA)

The owner, 12/03/2026: "OOA needs to pass all unusual options activity for a ticker back to OSA, like heavy call
volume". The host shows every polled record to an activity tracker (`cpp/src/marketdata/options_activity.h`) and,
every rescan (5 seconds) with new data, writes:

| Path | What it is |
|---|---|
| `activity/<YYYY-MM-DD>/<SYM>.json` | `ooa_options_activity/1`: call / put volume and ratio, near expiry (7 days) and OTM volumes, unusual call / put volume and how much was bought at the ask, `flags`, and `unusual` (up to 25 contracts: volume, the last 5 minutes' volume, open interest, last / bid / ask, the last trade's side, moneyness, why) |
| `activity_latest.json` | `ooa_options_activity_latest/1`: every ticker's summary and flags (no contract list), the most flagged first |

A contract is unusual when its volume is 100 or more and: volume above open interest (new positions opened today),
or volume 5x the ticker's median contract volume and 500+, or 200+ contracts in the last 5 minutes (a burst).

Ticker flags: `heavy_call_volume`, `heavy_put_volume` (3x the other side, 500+), `call_buying_at_ask`,
`put_buying_at_ask` (most unusual volume bought at the ask), `otm_call_buying` (OTM calls 60%+ of call volume, mostly
bought at the ask: the uncovered call pattern), `near_expiry_calls`, `near_expiry_puts` (7 days or less, 3x the other
side, 300+), `volume_over_open_interest`.

It covers every polled ticker: the cores' own and every name in `requests/*.txt`, so OSA gets the activity of any
ticker it requests. Open interest is known for the names in OSA's daily chain files; elsewhere the
volume-over-open-interest test is skipped. The last trade's side is one print per poll (Alpaca's snapshot has no
tape), so read the at-ask shares as a sample, not every trade. Volumes start again each US Eastern day.

The activity sees the same +/- `strike_pct` window as the feed (above): far OTM contracts outside it are not in
the counts (OTM volume, `otm_call_buying`, unusual contracts). Run the host with a wider `--strike-pct` (or 0)
if those wings matter.
