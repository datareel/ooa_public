# src/gui

The C++ windows (wxWidgets 3.3, the static EPDB build), in osa_prod's style.

| File | What it is for |
|---|---|
| ooa_launcher.cpp, launcher_config.h | the app launcher (copied from osa_prod's cpp/osa_launcher) |
| ooa_manual_trader.cpp | the Manual Trader: chain, ticket, templates, preview, submit, working orders, positions, activity |
| ooa_portfolio.cpp | positions with Greeks, daily P&L, attribution, the book's payoff |
| ooa_vol_surface.cpp | smiles by expiry and the what-if grid |
| ooa_ai_traders.cpp | the AI traders' scoreboard, decisions, playbook, Kill / Resume |
| gui_common.h / gui_common.cpp | the API client, window options, the headless snapshot, the payoff chart, list helpers, the broker HALT button (shown only next to an `ooa_broker` program) |
| view_common.h / view_common.cpp | colours, cards, fonts, messages (copied from osa_prod's cpp/osamon), the OOA icon and the Help menu (AddOoaHelpMenu: Legal Notices, About OOA) |
| icons/ooa.svg, icons/ooa_icon_<size>.png | the OOA site style icon (docs/images/ooa_icon): the GNOME entries and the windows |
| ooa_icon_png.h, icons/make_icon_header.py | the icon PNGs embedded for SetOoaIcons (generated, do not edit the .h) |
| ooa_notice_text.h.in | CMake writes `<build>/generated/ooa_notice_text.h` from it with the repo's NOTICE and version.txt (the Help menu text) |

## Docs

- ooa_public `docs/guides/windows.md`
- ooa_public `docs/developer.md`
