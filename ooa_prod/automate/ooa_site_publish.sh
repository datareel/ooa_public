#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
#
# ooa_site_publish.sh - publish the production core's (and the one public AI trader's) trades and results to the website
# (https://ocacore.com/options/), the way OSA and OCA publish their traders (oca_prod automate/oca_upload.sh):
# write the export with `ooa cores site`, then rsync it over ssh to the web server's data folder, which the site's
# PHP pages read. See docs/website.md.
#
#   ooa_site_publish.sh once           export, then upload (when uploads are on)
#   ooa_site_publish.sh loop [SEC]     the same every SEC seconds (default OOA_SITE_EVERY, 300) until stopped;
#                                      automate/ooa_cores.sh host starts this beside the host
#   ooa_site_publish.sh export         export only (no upload)
#
# Uploads are OFF unless OOA_UPLOAD=1 (the environment or ~/.config/ooa/ooa.env). Off, the upload is only logged
# ("upload off: would upload ..."), so no test or demo ever reaches the server. A pause file
# ($OOA_DATA/var/ooa_upload.off) stops uploads without a restart.
#
# Settings (environment; the defaults are the current website, the same server as OSA and OCA):
#   OOA_CORES             $OOA_DATA/cores                 OOA_SITE_OUT          $OOA_DATA/website
#   OOA_UPLOAD_HOST       web.example.com         OOA_UPLOAD_PORT       2222
#   OOA_UPLOAD_ADMIN_DEST /home/USER/ooa_data/proc/admin (the private admin export, outside the web root)
#   OOA_UPLOAD_DEST       /home/USER/ooa_data/site   OOA_UPLOAD_KEY        a PUBLIC key (.pub) naming the agent's key
#                                                         (else OSA_UPLOAD_KEY, else the agent's keys)
#   OOA_UPLOAD_RETRIES    3                               OOA_UPLOAD_WAIT       20 (seconds, doubled each retry)
#   OOA_UPLOAD_IO_TIMEOUT 120                             OOA_UPLOAD_MAX_TIME   600 (seconds per attempt)
# The upload key: no plain text key file is ever used (12/10/2026). The private key comes only from the encrypted
# secrets store (drsecrets.sh upload) into an ssh-agent; OOA_UPLOAD_KEY / OSA_UPLOAD_KEY may only name its public
# key (.pub). A private key file there is refused and nothing is uploaded.
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
OOA="${OOA_BIN:-$REPO/cpp/bin/ooa}"
[ -f "$HOME/.config/ooa/ooa.env" ] && source "$HOME/.config/ooa/ooa.env"
DATA="${OOA_DATA:-$HOME/ooa_data}"
ROOT="${OOA_CORES:-$DATA/cores}"
OUT="${OOA_SITE_OUT:-$DATA/website}"
LOG="${OOA_SITE_LOG:-$OUT/updates.log}"
OOA_UPLOAD_HOST=${OOA_UPLOAD_HOST:-web.example.com}
OOA_UPLOAD_PORT=${OOA_UPLOAD_PORT:-2222}
OOA_UPLOAD_DEST=${OOA_UPLOAD_DEST:-/home/USER/ooa_data/site}
OOA_UPLOAD_ADMIN_DEST=${OOA_UPLOAD_ADMIN_DEST:-/home/USER/ooa_data/proc/admin}
OOA_UPLOAD_RETRIES=${OOA_UPLOAD_RETRIES:-3}
OOA_UPLOAD_WAIT=${OOA_UPLOAD_WAIT:-20}
OOA_UPLOAD_IO_TIMEOUT=${OOA_UPLOAD_IO_TIMEOUT:-120}
OOA_UPLOAD_MAX_TIME=${OOA_UPLOAD_MAX_TIME:-600}
OOA_UPLOAD_OFF_FILE=${OOA_UPLOAD_OFF_FILE:-$DATA/var/ooa_upload.off}

mkdir -p "$OUT"
log() { echo "$(date '+%Y-%m-%d %H:%M:%S') $*" | tee -a "$LOG"; }

do_export() {
  local msg
  if ! msg=$("$OOA" cores site --root "$ROOT" --out "$OUT" 2>&1); then
    log "ERROR - export failed: $msg"
    return 1
  fi
  # The private admin export (the admin page and User Login): every core, its plan and policy, the manager
  if ! msg=$("$OOA" cores admin --root "$ROOT" --data "$DATA" --out "$OUT/admin" 2>&1); then
    log "WARNING - admin export failed: $msg"
  fi
  return 0
}

# upload_id_ok PATH: empty (the agent's keys) or a public key file; never a private key file
UPLOAD_ID=""
upload_id_ok() {
  [ -z "$1" ] && return 0
  case "$1" in *.pub) ;; *) return 1 ;; esac
  [ -f "$1" ] || return 1
  grep -q "PRIVATE KEY" "$1" && return 1
  return 0
}

# rsync_one SRC DEST_DIR: one file to the web server, with retries
rsync_one() {
  local SRC=$1 DEST=$2
  local SSH="ssh -p $OOA_UPLOAD_PORT -o BatchMode=yes -o ConnectTimeout=30 -o ServerAliveInterval=15 -o ServerAliveCountMax=4"
  [ -n "$UPLOAD_ID" ] && SSH="$SSH -i $UPLOAD_ID -o IdentitiesOnly=yes"
  local LIMIT=""
  command -v timeout >/dev/null 2>&1 && LIMIT="timeout --kill-after=30 $OOA_UPLOAD_MAX_TIME"
  local attempt=1 tries=$((OOA_UPLOAD_RETRIES + 1)) wait=$OOA_UPLOAD_WAIT rc=0
  while true; do
    $LIMIT rsync -a --timeout="$OOA_UPLOAD_IO_TIMEOUT" --rsync-path="mkdir -p $DEST && rsync" \
      -e "$SSH" "$SRC" "$OOA_UPLOAD_HOST:$DEST/" >>"$LOG" 2>&1
    rc=$?
    if [ $rc -eq 0 ] || [ $rc -eq 24 ]; then
      log "uploaded $SRC to $OOA_UPLOAD_HOST:$DEST/"
      return 0
    fi
    case $rc in 1|2|4) log "ERROR - upload of $SRC failed, rsync exit $rc (bad options or protocol), not retrying"; return $rc ;; esac
    if [ $attempt -ge $tries ]; then
      log "ERROR - upload of $SRC failed after $tries attempts (rsync exit $rc)"
      return $rc
    fi
    log "WARNING - upload attempt $attempt of $SRC failed (rsync exit $rc), retrying in ${wait}s"
    sleep "$wait"
    wait=$((wait * 2))
    attempt=$((attempt + 1))
  done
}

do_upload() {
  local SRC="$OUT/ooa_site.json"
  [ -f "$SRC" ] || { log "ERROR - nothing to upload: $SRC"; return 1; }
  if [ "${OOA_UPLOAD:-0}" != "1" ]; then
    log "INFO - upload off (OOA_UPLOAD is not 1): would upload $SRC to $OOA_UPLOAD_HOST:$OOA_UPLOAD_DEST/ and the admin export to $OOA_UPLOAD_ADMIN_DEST/"
    return 0
  fi
  if [ -e "$OOA_UPLOAD_OFF_FILE" ]; then
    log "INFO - upload paused ($OOA_UPLOAD_OFF_FILE exists)"
    return 0
  fi
  # The upload key from the encrypted secrets (osa_prod automate/drsecrets.sh), as OSA and OCA load it
  if [ -f "${DRSECRETS_DIR:-$HOME/.drsecrets}/upload_key.enc" ]; then
    # shellcheck disable=SC1090
    source "${DRSECRETS:-$HOME/git/osa_prod/automate/drsecrets.sh}" upload >/dev/null 2>&1 || log "WARNING - drsecrets: the upload key is not loaded"
  fi
  UPLOAD_ID=${OOA_UPLOAD_KEY:-${OSA_UPLOAD_KEY:-}}
  if ! upload_id_ok "$UPLOAD_ID"; then
    log "ERROR - upload refused: $UPLOAD_ID is not a public key (.pub). No plain text key file is used: load the key with drsecrets.sh upload (an ssh-agent)"
    return 1
  fi
  rsync_one "$SRC" "$OOA_UPLOAD_DEST" || return $?
  # The one public AI trader, "AI Trader" (personal 12/08/2026); its export says "production": null when none is marked
  [ -f "$OUT/ooa_site_ai.json" ] && rsync_one "$OUT/ooa_site_ai.json" "$OOA_UPLOAD_DEST"
  [ -f "$OUT/admin/ooa_admin.json" ] && rsync_one "$OUT/admin/ooa_admin.json" "$OOA_UPLOAD_ADMIN_DEST"
  return 0
}

cmd="${1:-once}"
case "$cmd" in
  export) do_export ;;
  once) do_export && do_upload ;;
  loop)
    # Each round is a new `once`: ~/.config/ooa/ooa.env (the upload switch, the interval) is read again, no restart
    # needed. A broken ooa.env: this round uses the settings read before it.
    ENVF="$HOME/.config/ooa/ooa.env"
    round() {
      if [ -f "$ENVF" ] && ! bash -n "$ENVF" 2>/dev/null; then
        log "ERROR - $ENVF has a syntax error: the settings read before it stay in use"
        do_export && do_upload
        return
      fi
      bash "$0" once
      # shellcheck disable=SC1090
      [ -f "$ENVF" ] && source "$ENVF"
    }
    trap 'round; exit 0' TERM INT    # one last publish with the host's final snapshot
    while true; do
      round
      every="${2:-${OOA_SITE_EVERY:-300}}"
      [[ "$every" =~ ^[0-9]+$ ]] && [ "$every" -ge 10 ] || { log "WARNING - OOA_SITE_EVERY '$every' is wrong: 300"; every=300; }
      sleep "$every" & wait $!
    done ;;
  *) sed -n 7,30p "$0"; exit 1 ;;
esac
