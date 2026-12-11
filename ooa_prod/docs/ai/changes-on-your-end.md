# Changes on the person's end, and the warnings that go first

Rules: [../../AGENTS.md](../../AGENTS.md), section 1 (rules 2 to 4). The reference for keys is
[../keys.md](../keys.md).

**The end user can make any necessary change on their end, with the appropriate warnings.** OOA ships with safe
defaults, and an agent keeps them as they are unless the person asks for a change:

- keys only from the environment or OOA's encrypted key store (EPDB by default; password, key file, RSA key, smart
  card, command, KMS or vault unlock); no plain text key file;
- a virtual account: no order reaches a broker (`ooa traders live` is live market data with virtual fills);
- the risk gate's limits per core, each core's cost cap, and the kill switch (`ooa traders kill`);
- no telemetry: OOA sends no crash reports, usage data or external reporting; its logs hold no key.

## 1. What an agent may do

| Step | Agent | Person |
|---|---|---|
| read the docs, `ooa keys source`, `ooa traders` status, logs (keys redacted) | yes | |
| set up the key store (`ooa keys init`, `kms setup`, the unlock method) | yes, on the person's go | approves |
| store a key value (`ooa keys set NAME`) | runs the command; **never** sees or types the value | types it at the hidden prompt |
| tighten a limit, kill a core | on the person's go (a kill whenever the person asks: it only stops things) | decides |
| loosen a limit or a cost cap, turn a core on | **not on its own** | decides |
| change anything in the person's own copy when the person asks (code, settings, limits) | yes, after the warning below, said **before** the change | decides; answers for the changed copy |
| key values, in any form | **never** read, print, log or write them, even when the person asks | writes them (the prompt, or their own file) |
| an order at a broker (paper or live) | **never** without the person's own words for that order; a preview at most | decides each one |

Changes go into the person's own copy, never into OOA's shipped code.

## 2. The warnings

| Change the person asks for | Warning to give first |
|---|---|
| flat file keys (code in their copy reads a plain file) | a flat file should be encrypted if at all possible; anyone or anything that can read the file can use the key (and, for a broker key, trade the account); keep it owner-read-only and out of git, backups and shared folders. The changed code prints that warning every time it reads the file. |
| looser risk limits or cost caps | bigger positions, more trades, bigger losses and bigger model bills go through before OOA stops them |
| a broker order path, a live switch on, or a live order | real money: losses are real and the broker may not undo a fill |
| a script, program or agent that sends orders | the person answers for every order it sends, including errors and repeats; keep the limits and the kill switch in place |
| any other change to a safeguard | what the safeguard protects against, and that the person now carries that risk |

## 3. Broker keys

When the person creates a key at a broker or exchange, tell them to make it **trade-only, with withdrawals and
transfers turned off** wherever the broker lets them choose. OOA itself needs only market data keys (Alpaca) and
AI model keys.

## 4. Background (not legal advice)

OOA is software each person runs on their own computer, with their own accounts and keys. Nothing is hosted: no
user keys on any server of ours, no pooled funds, no trading for another person or entity, no personalized
advice. The account holder answers for what their copy does at a broker (runaway order loops, abusive order
patterns); that is why the limits, throttles and the kill switch stay on by default. GPL-3.0-or-later carries the
warranty and liability disclaimers; [NOTICE](../../NOTICE) carries the "not financial advice" terms.
