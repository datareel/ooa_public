# docs/ai: task guides for AI-assisted work

Guides for an AI agent that assists a person with OOA (start with [../../AGENTS.md](../../AGENTS.md): its rules
apply to every guide). Each guide gives the commands in order, what each one changes, and how to check it worked.
[../../llms-full.txt](../../llms-full.txt) holds AGENTS.md and these guides in one file.

| File | What it is for |
|---|---|
| [building.md](building.md) | tools, the CMake build, the tests, the windows, the GNOME entries |
| [setup.md](setup.md) | a node: folders, environment, config files, the launcher, cores, the process manager |
| [keys.md](keys.md) | the keys: OOA's encrypted key store (EPDB default), unattended unlock (KMS, vault, command, RSA, key file), checks |
| [data-connections.md](data-connections.md) | market data: Alpaca OPRA, recordings and replays, open interest, OSA on the same node, standalone |
| [ai-traders.md](ai-traders.md) | the AI trader backends and their keys, cost caps, the kill switch, the risk gate |
| [testing-and-upgrades.md](testing-and-upgrades.md) | tests, parity with the Python development version, DataReel upgrades, updating a node |
| [changes-on-your-end.md](changes-on-your-end.md) | a change the person asks for on their end (flat file keys, looser limits, order paths) and the warning that goes first |
| [troubleshooting.md](troubleshooting.md) | read-only checks, problems by area, when to stop |
