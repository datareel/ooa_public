# Manual trading workflows

Step by step in the Manual Trader ([windows.md](windows.md#manual-trader)). Every order is virtual: it goes to the
engine's order manager and fill simulator and is journaled, like an order from the CLI or a strategy. The engine
checks it the same way whether it came from the window, the API or a script ([../models.md](../models.md)).

## A single option

1. Type the ticker in **Underlying** and press Enter; pick the **Expiry**.
2. Click the **ask** to buy (or the **bid** to sell) on the strike you want. The leg's intent follows your position:
   BTO / STO when you hold none, BTC to buy back a short, STC to sell a long. The limit is set to the price you
   clicked.
3. Set **Quantity**; keep **limit** or choose **market**, **stop** (with **Stop**) or **stop_limit** (both), and
   **DAY** or **GTC**.
4. **Preview**. Read the estimated fill (a buy at the ask, a sell at the bid, plus any slippage), the fee, the cash
   change and the buying power after. A preview that would be rejected says why (for example "insufficient buying
   power", "naked short call not allowed in a cash account", "liquidity floor: ...").
5. **Submit...** and confirm. A marketable order fills at once against the current quote; a limit away from the
   market, a stop not yet triggered, or a size larger than the displayed size waits in **Working orders**.

## A spread or a combo

1. Select a strike row in the chain.
2. Pick a template and click **Build at selected strike**:

   | Template | Legs (at the selected strike S and its neighbours) |
   |---|---|
   | Vertical call (bull) | BTO call S, STO call S+1 |
   | Vertical put (bear) | BTO put S, STO put S-1 |
   | Long straddle / Short straddle | BTO (STO) call S and put S |
   | Long strangle / Short strangle | BTO (STO) call S+1 and put S-1 |
   | Iron condor | BTO put S-2, STO put S-1, STO call S+1, BTO call S+2 |
   | Calendar (call) | BTO call S of the next expiry, STO call S of this expiry |

   Or add legs one by one by clicking bids and asks; **Flip side** turns the selected leg from buy to sell.
3. Market, or a limit as the **net per share**: a debit is positive (pay at most this), a credit negative (receive at
   least this). A net limit of `-1.50` means a credit of 1.50 or more.
4. **Preview** shows each leg's estimated fill, the net, the margin requirement after (a credit spread needs its
   width, an iron condor its wider side), the max profit and loss and the payoff at the first expiry.
5. **Submit...**. Combos fill all or none: every leg needs a quote, and the displayed size of each leg must cover the
   whole order; until then the order waits.

Short legs in a cash account are refused; use a margin account for credit spreads (`--account margin`, which the
demo engine uses).

## Modify or cancel a working order

In **Working orders**, select the order:

- **Cancel order** cancels it (a partly filled order keeps its fills).
- **Modify...** asks for a new limit and / or a new total quantity. The engine cancels the order and submits a new one
  for the rest (the new order's decision records `replaces: <old id>`). The reply shows the new order id and state.

## Close a position

In **Positions**, select it and click **Close position (to ticket)**: the ticket gets the closing order (STC for a
long, BTC for a short) for the whole quantity as a market order and previews it. Change the type or quantity if you
like, then **Submit...**. Positions you do not close are settled at expiry: exercised or assigned when in the money
by $0.01 or more, cash settled for index options, otherwise expired worthless.

## Through the API instead

The window's calls, for scripts ([../reference/api.md](../reference/api.md)):

    curl -s -X POST http://127.0.0.1:8787/api/preview -d '{"intent":"BTO","symbol":"SYN261218C00100000","qty":1}'
    curl -s -X POST http://127.0.0.1:8787/api/order   -d '{"legs":[{"intent":"BTO","symbol":"SYN261218C00100000"},{"intent":"STO","symbol":"SYN261218C00105000"}],"qty":1,"type":"limit","limit":"1.20"}'
    curl -s -X POST http://127.0.0.1:8787/api/replace -d '{"order_id":5,"limit":"1.25"}'
    curl -s -X POST http://127.0.0.1:8787/api/cancel  -d '{"order_id":6}'
