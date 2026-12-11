#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
#
# OOA desktop files - GNOME menu entries and task bar icons for the C++ OOA windows and the OOA launcher
# (modeled on osa_prod's automate/osa_desktop_files.sh).
#
#   ooa_desktop_files.sh             dry run: print the files it would write
#   ooa_desktop_files.sh --install   write them for this user
#   ooa_desktop_files.sh --remove    remove them
#
# GNOME shows a window's icon in the task bar and the Activities overview only when a .desktop file matches the
# window: on Wayland by the application id (the program name), on X11 by WM_CLASS (StartupWMClass; each OOA window
# sets its program name as its WM_CLASS). This writes, for the current user only:
#   ~/.local/share/applications/ooa_<window>.desktop       one per window below
#   ~/.local/share/icons/hicolor/scalable/apps/ooa.svg     the OOA site style icon (docs/images/ooa_icon/ooa-icon.svg)
#   ~/.local/share/icons/hicolor/<size>/apps/ooa.png       the same icon, 16 to 256 pixels (small sizes drop the label)
# Every file name starts with ooa_ (or is ooa.svg / ooa.png): nothing of OSA's (osa_*.desktop, osa.png) is touched.
#
#   ooa_launcher         C++  the OOA apps launcher         automate/ooa_launcher.sh
#   ooa_manual_trader    C++  manual option orders          cpp/bin/ooa_manual_trader
#   ooa_portfolio        C++  portfolio, Greeks and P&L     cpp/bin/ooa_portfolio
#   ooa_vol_surface      C++  vol surface and what-if       cpp/bin/ooa_vol_surface
#   ooa_ai_traders       C++  the AI options traders        cpp/bin/ooa_ai_traders
#
# The windows talk to a running ooa engine (automate/ooa_engine.sh demo|live). Run again after moving the repo;
# the entries point at OOA_REPO (default this checkout). Virtual trading only.
#
# NOTICE: Rules based automation from public market data. It is not financial advice.

if [ -z "${OOA_REPO}" ]; then
    export OOA_REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
fi

ACTION=dry_run
case "$1" in
    "") ;;
    --install) ACTION=install ;;
    --remove) ACTION=remove ;;
    -h|--help) sed -n '7,/^# NOTICE/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "ERROR - Unknown argument $1 (use --install, --remove or no argument for a dry run)"; exit 1 ;;
esac

APPS_DIR=${XDG_DATA_HOME:-${HOME}/.local/share}/applications
ICONS_DIR=${XDG_DATA_HOME:-${HOME}/.local/share}/icons/hicolor
ICON_SRC=${OOA_REPO}/cpp/src/gui/icons/ooa.svg
ICON_DEST=${ICONS_DIR}/scalable/apps/ooa.svg
PNG_SRC=${OOA_REPO}/cpp/src/gui/icons
SIZES="16 24 32 48 64 128 256"

# id|name|comment|command|categories ("-": none, so GNOME lists it under Other; default Office;Finance;)
WINDOWS="ooa_launcher|OOA Apps|Pick and start the OOA windows, engines and AI traders|${OOA_REPO}/automate/ooa_launcher.sh|-
ooa_manual_trader|OOA Manual Trader|Option chain, multi-leg order ticket with preview (fills, fees, margin, Greeks, payoff), working orders and positions (virtual)|${OOA_REPO}/cpp/bin/ooa_manual_trader
ooa_portfolio|OOA Portfolio|Account, positions with Greeks, daily P&L, Greek attribution and the book's payoff|${OOA_REPO}/cpp/bin/ooa_portfolio
ooa_vol_surface|OOA Vol Surface|Implied volatility smiles by expiry and the book's what-if grid|${OOA_REPO}/cpp/bin/ooa_vol_surface
ooa_ai_traders|OOA AI Traders|The AI options traders: scoreboard, decisions, playbooks and kill switch (virtual)|${OOA_REPO}/cpp/bin/ooa_ai_traders"

desktop_file() {   # id name comment command categories
    cat <<EOT
[Desktop Entry]
Type=Application
Name=$2
Comment=$3
Exec=$4
Icon=ooa
Terminal=false
EOT
    [ "$5" != "-" ] && echo "Categories=${5:-Office;Finance;}"
    echo "StartupWMClass=$1"
}

# Writes a file only when it is new or different, through a temp file renamed into place (as osa_desktop_files.sh:
# GNOME Shell watches these folders). put SRC DEST: 0 when DEST changed, 1 when it was already so.
changed=0
put() {
    if [ -f "$2" ] && cmp -s "$1" "$2"; then return 1; fi
    mkdir -p "$(dirname "$2")"
    cp -f "$1" "$2.tmp.$$" && mv -f "$2.tmp.$$" "$2" && changed=1
}
TMP=$(mktemp) || exit 1
trap 'rm -f "${TMP}"' EXIT

if [ ! -f "${ICON_SRC}" ]; then
    echo "ERROR - Missing the OOA icon ${ICON_SRC}"
    exit 1
fi

while IFS='|' read -r id name comment command categories; do
    case "${id}" in ooa_*) ;; *) echo "ERROR - ${id}: OOA entries must start with ooa_"; exit 1 ;; esac
    file=${APPS_DIR}/${id}.desktop
    case ${ACTION} in
        dry_run)
            echo "Would write ${file}:"
            desktop_file "${id}" "${name}" "${comment}" "${command}" "${categories}" | sed 's/^/    /'
            ;;
        install)
            desktop_file "${id}" "${name}" "${comment}" "${command}" "${categories}" > "${TMP}"
            if put "${TMP}" "${file}"; then echo "Wrote ${file}"; else echo "Unchanged ${file}"; fi
            ;;
        remove)
            if [ -f "${file}" ]; then rm -f "${file}" && changed=1 && echo "Removed ${file}"; fi
            ;;
    esac
done <<< "${WINDOWS}"

case ${ACTION} in
    dry_run) echo "Would copy ${ICON_SRC} to ${ICON_DEST}" ;;
    install) if put "${ICON_SRC}" "${ICON_DEST}"; then echo "Wrote ${ICON_DEST}"; else echo "Unchanged ${ICON_DEST}"; fi ;;
    remove) if [ -f "${ICON_DEST}" ]; then rm -f "${ICON_DEST}" && changed=1 && echo "Removed ${ICON_DEST}"; fi ;;
esac

for size in ${SIZES}; do
    src=${PNG_SRC}/ooa_icon_${size}.png
    icon=${ICONS_DIR}/${size}x${size}/apps/ooa.png
    [ -f "${src}" ] || continue
    case ${ACTION} in
        dry_run) echo "Would copy ${src} to ${icon}" ;;
        install) if put "${src}" "${icon}"; then echo "Wrote ${icon}"; else echo "Unchanged ${icon}"; fi ;;
        remove) if [ -f "${icon}" ]; then rm -f "${icon}" && changed=1 && echo "Removed ${icon}"; fi ;;
    esac
done

if [ ${ACTION} != dry_run ] && [ ${changed} = 0 ]; then
    echo "Done. Nothing changed."
elif [ ${ACTION} != dry_run ]; then
    command -v update-desktop-database > /dev/null && update-desktop-database "${APPS_DIR}" 2> /dev/null
    command -v gtk-update-icon-cache > /dev/null && gtk-update-icon-cache -q -t "${ICONS_DIR}" 2> /dev/null
    echo "Done. Open the windows again; GNOME picks up new desktop files within a few seconds."
else
    echo "Dry run: nothing written. Run with --install to write these files."
fi
exit 0
