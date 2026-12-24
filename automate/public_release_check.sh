#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# public_release_check.sh - the last check before this repo (or a release of it) is published: every tracked file,
# the ooa_prod/ copy and this repo's own files alike, is scanned for the private names of the name list, for key
# material, and for binaries. ooa_prod_staging_sync.sh checks only the copy; this checks the whole tree. Read only.
#
#   automate/public_release_check.sh [--names FILE] [--ref REF]
#     --names   the private name list (default ~/.config/ooa/publish_names.list, else OSA's; "FROM<TAB>TO" a line)
#     --ref     check the files of a commit instead of the working tree (e.g. master)
# Exit 0 clean, 1 something found (each hit printed as path:line), 64 options.
set -u
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
NAMES=${HOME}/.config/ooa/publish_names.list
[ -f "${NAMES}" ] || NAMES=${HOME}/.config/osa/publish_names.list
CUTS=${HOME}/.config/ooa/publish_cuts.json   # its "refuse" words (ooa_prod_staging_sync.sh) are looked for too
REF=""
while [ $# -gt 0 ]; do
    case "$1" in
        --names) NAMES=$2; shift 2 ;;
        --ref) REF=$2; shift 2 ;;
        *) echo "usage: $0 [--names FILE] [--ref REF]" >&2; exit 64 ;;
    esac
done
[ -f "${NAMES}" ] || { echo "ERROR - no name list ${NAMES}" >&2; exit 64; }
W=$(mktemp -d "${TMPDIR:-/tmp}/ooa_release_check.XXXXXX")
trap 'rm -rf "${W}"' EXIT
if [ -n "${REF}" ]; then
    git -C "${HERE}" archive "${REF}" | tar -x -C "${W}" || { echo "ERROR - git archive of ${REF} failed" >&2; exit 64; }
else
    (cd "${HERE}" && git ls-files -z | xargs -0 cp --parents -t "${W}" 2>/dev/null)
fi
python3 - "${W}" "${NAMES}" "${CUTS}" <<'EOF'
import json, os, re, sys
root, names = sys.argv[1], sys.argv[2]
words = []
for line in open(names, encoding='utf-8'):
    line = line.rstrip('\n')
    if line.strip() and not line.lstrip().startswith('#') and '\t' in line:
        a = line.split('\t', 1)[0]
        if a:
            words.append(a)
cut = [w.lower() for w in json.load(open(sys.argv[3], encoding='utf-8')).get('refuse', [])] if os.path.isfile(sys.argv[3]) else []
# Key material: private keys, and the shapes of the provider keys OOA uses (the names of the variables are fine)
keys = re.compile(r'-----BEGIN [A-Z ]*PRIVATE KEY-----|\bsk-ant-[A-Za-z0-9_-]{20,}|\bAIza[0-9A-Za-z_-]{30,}|'
                  r'\b(?:AK|PK)[A-Z0-9]{16,}\b')
hits = 0
for d, _, files in os.walk(root):
    for f in files:
        p = os.path.join(d, f)
        rel = os.path.relpath(p, root)
        for w in words:
            if w in rel:
                print('NAME in path: %s (%s)' % (rel, w[:2] + '...')); hits += 1
        raw = open(p, 'rb').read()
        if raw[:4] == b'\x7fELF':
            print('BINARY: %s' % rel); hits += 1
            continue
        try:
            text = raw.decode('utf-8')
        except UnicodeDecodeError:
            continue
        for n, line in enumerate([rel] + text.split('\n')):
            if any(w in line.lower() for w in cut):
                print('PRIVATE WORD: %s:%d' % (rel, n)); hits += 1
            for w in words:
                if w in line:
                    print('NAME: %s:%d (%s)' % (rel, n, w[:2] + '...')); hits += 1
            if keys.search(line) and '3plibs/' not in rel:
                print('KEY?: %s:%d' % (rel, n)); hits += 1
print('public_release_check: %d hit(s) in %d name(s) checked' % (hits, len(words)))
sys.exit(1 if hits else 0)
EOF
