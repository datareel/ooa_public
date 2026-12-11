# ooa_icon

The OOA logo, in the ocacore.com site style: the violet options payoff (hockey stick plus the smooth pink curve) with a
dashed strike line, on the dark navy tile with a violet rounded border and the spaced OOA label. Every OOA logo comes
from this set (owner, 2026-12-08): the documents, the C++ window title bar and task bar icons (cpp/src/gui/icons, the
same PNGs, embedded by make_icon_header.py), the GNOME menu entries (automate/ooa_desktop_files.sh), the engine's web
monitor (cpp/web/favicon.svg), the Tk windows here (python/ooa/gui/icons, set by tk_root), and ocacore.com/options.

| | |
|---|---|
| Status | development (the same files as ooa_prod docs/images/ooa_icon) |
| Runs from | nothing: copied as is from claude_code_docs ocacore/site_style_icons/ooa_icon (gen_icons.py there makes them) |
| Production version | ooa_prod docs/images/ooa_icon (the same files) |

## Files

| File | What it is for |
|---|---|
| ooa-icon.svg | the full logo with the OOA label (48 px and up), labels as outlines so no fonts are needed |
| ooa-icon-small.svg | 16 to 32 px: the payoff without the label and grid, so it stays readable |
| favicon.svg | the web page icon (same as ooa-icon-small.svg) |
| favicon.ico | the web page icon, 16 and 32 px |
| ooa-icon.ico | Windows icon, 16 to 256 px |
| ooa-icon.icns | macOS icon |
| apple-touch-icon.png | 180 px home screen icon |
| png/ooa-icon-<size>.png | PNGs, 16 to 1024 px |
