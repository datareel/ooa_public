# Standalone: OOA on a node of its own

The owner, 12/03/2026: "if on its own node it would be paying for its own feeds running apart from OSA altogether";
then "build the standalone source now and just keep them disabled". Off by default: with OSA on the same node, OOA
reads OSA's bar feed, news database, screener files and daily chain files (docs/cores.md), so no data feed is paid
for twice.

## The switch

`OOA_STANDALONE=1` in `~/.config/ooa/ooa.env` (read when `automate/ooa_manager.sh` starts the manager: stop and start
the manager after changing it), or `ooa cores host --standalone`. Then:

| Input | Shared with OSA (default) | Standalone |
|---|---|---|
| Option quotes | OOA's Alpaca option snapshots | the same |
| Underlying prices | OSA's live minute bars, Alpaca only for the rest | Alpaca stock snapshots (one batched call per poll) |
| News for the AI | OSA's news database (`automate/ooa_osa_news.sh`) | Alpaca news, every symbol (`ooa_standalone_feeds.py news`, every 120 s) |
| Ideas for the watch list | OSA's SIP top 10 and gainers | Alpaca's most actives and top movers (`ooa_standalone_feeds.py ideas`, every 120 s) |
| Open interest | OSA's daily chain files | Alpaca's option contracts (`ooa_standalone_feeds.py oi`, every 6 hours, the cores' underlyings) |
| Shared feed / activity for OSA | written | still written (nothing on the node reads them) |

Files: `$OOA_DATA/news/alpaca/items/<UTC day>.jsonl` (+ `cursor.json`), `$OOA_DATA/ideas/alpaca_ideas.json`,
`$OOA_DATA/standalone/all_stocks/<SYM>/<SYM>_options_<ts>.csv` (3 newest per name). Log:
`$OOA_DATA/logs/ooa_standalone_feeds.log`. Every call is a read-only GET on OOA's own Alpaca account (the keys from
the environment, else OOA's encrypted key store through `ooa keys exec --stdin`, which hands them to the feeds on
standard input and never puts them in any process's environment; [keys.md](keys.md)).

Checked 12/03/2026 against the live account (read only): 524 news items in 8 hours, 25 most actives and 20 gainers,
4,694 contracts with open interest for SPY and AAPL; a standalone host poll of SPY loaded 3,616 of them and made no
OSA file read. Test: `standalone_ideas_and_news`.
