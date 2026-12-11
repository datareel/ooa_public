#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
#
# ooa_prod_staging_sync.sh - refresh the PROD staging area ooa_public/ooa_prod from ooa_prod's master, the same way
# osa_public keeps osa_public/osa_prod (osa_prod_staging_sync.sh, 11/21/2026; OOA follows it from 12/02/2026), with
# the names that never go into a published copy replaced first. DRY RUN unless --run. Nothing runs from the copy.
#
#   automate/ooa_prod_staging_sync.sh [--run] [--prod DIR] [--ref REF] [--names FILE]
#     --prod    the ooa_prod checkout to copy from (default ~/git/ooa_prod, the production checkout; never written)
#     --ref     the commit to copy (default its prod-git/master, else origin/master, else master)
#     --names   the private name list (default ~/.config/ooa/publish_names.list, else OSA's
#               ~/.config/osa/publish_names.list; owner-only: it holds the names):
#               "FROM<TAB>TO" a line, # comments; applied longest FROM first to every copied text file
#
# Steps: git archive of REF into a scratch folder (REFUSED if ooa_prod's private broker code came with it:
# cpp/src/broker, python/ooa_broker, docs/brokers.md); ooa_prod's site/ folder is left out (REFUSED if it is still there); key and node-gate scripts are left out if ooa_prod ever has them
# (automate/drsecrets.sh, automate/drtrade_node_gate.sh), and so is the internal Gemini plug-in
# (automate/ooa_agent_gemini.py, with its preset in automate/ooa_traders.example.json; 12/09/2026);
# ooa_prod/README_ooa_prod.md is kept; the PRIVATE REPOSITORY block of NOTICE and the <!-- private --> blocks of
# every Markdown file are removed; automate/public_copy/<path> replaces
# <path> (the copy's path after renames: generic AI prompts, the rules core's stubs); every FROM of the list
# replaced in contents and in file/folder names; REFUSED if any FROM is still in the copy, or a file is a binary
# (ELF); then (--run) ooa_prod/ is replaced with the copy and staged (git add), never committed or pushed here.
# Exit 0 done / dry run fine, 1 refused, 64 options.
set -u
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
PROD=${HOME}/git/ooa_prod
REF=""
NAMES=${HOME}/.config/ooa/publish_names.list
[ -f "${NAMES}" ] || NAMES=${HOME}/.config/osa/publish_names.list
RUN=0
while [ $# -gt 0 ]; do
    case "$1" in
        --run) RUN=1; shift ;;
        --prod) PROD=$2; shift 2 ;;
        --ref) REF=$2; shift 2 ;;
        --names) NAMES=$2; shift 2 ;;
        *) echo "usage: $0 [--run] [--prod DIR] [--ref REF] [--names FILE]" >&2; exit 64 ;;
    esac
done
[ -d "${PROD}/.git" ] || { echo "ERROR - ${PROD} is not a git checkout" >&2; exit 64; }
[ -f "${NAMES}" ] || { echo "ERROR - no name list ${NAMES} (FROM<TAB>TO a line)" >&2; exit 1; }
case "$(stat -c %a "${NAMES}")" in 600|400) ;; *) echo "ERROR - ${NAMES} must be owner-only (chmod 600)" >&2; exit 1 ;; esac
if [ -z "${REF}" ]; then
    REF=$(git -C "${PROD}" rev-parse --verify -q prod-git/master || git -C "${PROD}" rev-parse --verify -q origin/master || git -C "${PROD}" rev-parse --verify -q master)
fi
SHORT=$(git -C "${PROD}" rev-parse --short "${REF}") || exit 64
W=$(mktemp -d "${TMPDIR:-/tmp}/ooa_prod_staging.XXXXXX")
trap 'rm -rf "${W}"' EXIT
git -C "${PROD}" archive "${REF}" | tar -x -C "${W}" || { echo "ERROR - git archive of ${REF} failed" >&2; exit 1; }
# ooa_prod's broker code and its docs are private (export-ignore in ooa_prod's .gitattributes): if git archive still
# brought any of them (the attribute lost, a new path), nothing is copied. Checked here and again at the end.
broker_check() {
    local hit
    hit=$(cd "${W}" && find . -mindepth 1 \( -ipath ./cpp/src/broker -o -ipath './cpp/src/broker/*' -o -ipath ./python/ooa_broker \
          -o -ipath './python/ooa_broker/*' -o -ipath ./docs/brokers.md \) -print -quit)
    if [ -n "${hit}" ]; then
        echo "REFUSED - ooa_prod's broker code is private and never goes into the public copy (${hit#./}; export-ignore it in ooa_prod's .gitattributes)" >&2
        exit 1
    fi
}
broker_check
# ooa_prod/site/ is private to ooa_prod (owner 12/10): its code, examples and docs never go into the public copy
find "${W}" -mindepth 1 -maxdepth 1 -iname site -exec rm -rf {} +   # site, Site, SITE, or a link of that name
for f in automate/drsecrets.sh automate/drtrade_node_gate.sh automate/ooa_agent_gemini.py; do [ -e "${W}/${f}" ] && unlink "${W}/${f}"; done
# The presets that run a plug-in left out above go too (the example file keeps its layout: 2-space JSON)
if [ -f "${W}/automate/ooa_traders.example.json" ]; then
    python3 - "${W}/automate/ooa_traders.example.json" <<'PYEOF' || { echo "ERROR - ooa_traders.example.json did not filter" >&2; exit 1; }
import json, sys
p = sys.argv[1]
d = json.load(open(p, encoding='utf-8'))
d['traders'] = [t for t in d['traders'] if 'ooa_agent_gemini.py' not in json.dumps(t)]
open(p, 'w', encoding='utf-8').write(json.dumps(d, indent=2, ensure_ascii=False) + '\n')
PYEOF
fi
[ -f "${HERE}/ooa_prod/README_ooa_prod.md" ] && cp -p "${HERE}/ooa_prod/README_ooa_prod.md" "${W}/"
# ooa_prod's private-repository notes never go into the public copy (license scope, owner 12/09)
[ -f "${W}/NOTICE" ] && sed -i '/^PRIVATE REPOSITORY$/,/^$/d' "${W}/NOTICE"
find "${W}" -name '*.md' -exec sed -i '/^<!-- private -->$/,/^<!-- \/private -->$/d' {} +
# llms-full.txt is made from those Markdown files, so it holds their private blocks too
for f in "${W}"/llms*.txt; do [ -f "${f}" ] && sed -i '/^<!-- private -->$/,/^<!-- \/private -->$/d' "${f}"; done
if grep -q '^PRIVATE REPOSITORY$' "${W}/NOTICE" 2>/dev/null || grep -rq --include='*.md' --include='llms*.txt' '<!-- private -->' "${W}" ||
   grep -rq 'ooa_agent_gemini' "${W}/automate" "${W}/docs" 2>/dev/null; then
    echo "REFUSED - a private note is still in NOTICE or a Markdown file, or the Gemini plug-in is still named" >&2; exit 1
fi
python3 - "${W}" "${NAMES}" "${HERE}/automate/public_copy" <<'EOF' || exit 1
import os, shutil, sys
root, names, overlay = sys.argv[1], sys.argv[2], sys.argv[3]
rules = []
for line in open(names, encoding='utf-8'):
    line = line.rstrip('\n')
    if not line.strip() or line.lstrip().startswith('#'):
        continue
    if '\t' not in line:
        sys.exit('ERROR - a name list line without a TAB: %r' % line[:40])
    a, b = line.split('\t', 1)
    if a:
        rules.append((a, b))
rules.sort(key=lambda r: -len(r[0]))
changed = left = binary = 0
for d, _, files in os.walk(root):
    for f in files:
        p = os.path.join(d, f)
        if os.path.islink(p):
            continue
        with open(p, 'rb') as h:
            raw = h.read()
        if raw[:4] == b'\x7fELF':
            print('REFUSED binary %s' % os.path.relpath(p, root)); binary += 1; continue
        try:
            text = raw.decode('utf-8')
        except UnicodeDecodeError:
            continue                                   # not text: only a binary check
        new = text
        for a, b in rules:
            new = new.replace(a, b)
        for a, _ in rules:
            if a in new:
                print('REFUSED %s still holds a listed name' % os.path.relpath(p, root)); left += 1; break
        if new != text:
            with open(p, 'w', encoding='utf-8') as h:
                h.write(new)
            changed += 1
renamed = 0
for d, dirs, files in os.walk(root, topdown=False):  # file and folder names too, deepest first, so links stay right
    for f in files + dirs:
        g = f
        for a, b in rules:
            g = g.replace(a, b)
        if g != f:
            q = os.path.join(d, g)
            if os.path.lexists(q):
                print('REFUSED %s: renamed path already exists' % os.path.relpath(q, root)); left += 1; continue
            os.rename(os.path.join(d, f), q); renamed += 1
        for a, _ in rules:
            if a in g:
                print('REFUSED path %s still holds a listed name' % os.path.relpath(os.path.join(d, g), root)); left += 1; break
# OOA's own AI prompt policies and fixed rules are internal (owner 12/09): every file under automate/public_copy/
# (its path is the copy's path, after the renames) replaces that file in the copy, and must not hold a listed name
replaced = 0
if os.path.isdir(overlay):
    for d, _, files in os.walk(overlay):
        for f in files:
            src = os.path.join(d, f)
            rel = os.path.relpath(src, overlay)
            if rel == 'README.md':
                continue
            dst = os.path.join(root, rel)
            if not os.path.isfile(dst):
                print('REFUSED public_copy/%s replaces nothing in the copy' % rel); left += 1; continue
            text = open(src, encoding='utf-8').read()
            if any(a in text or a in rel for a, _ in rules):
                print('REFUSED public_copy/%s holds a listed name' % rel); left += 1; continue
            shutil.copyfile(src, dst); replaced += 1
print('names: %d rules, %d files changed, %d paths renamed, %d internal files replaced' % (len(rules), changed, renamed, replaced))
sys.exit(1 if left or binary else 0)
EOF
# Checked again after every step that renames or adds files, and before anything in the public repo changes (a dry
# run refuses too)
if [ -n "$(find "${W}" -mindepth 1 -maxdepth 1 -iname site -print -quit)" ]; then
    echo "REFUSED - ooa_prod/site/ is private and never goes into the public copy" >&2; exit 1
fi
broker_check
N=$(find "${W}" -type f | wc -l)
if [ ${RUN} -eq 0 ]; then
    echo "DRY RUN - would replace ${HERE}/ooa_prod with ooa_prod ${SHORT} (${N} files, names replaced); --run does it"
    exit 0
fi
cd "${HERE}" || exit 1
git rm -rq --cached ooa_prod >/dev/null 2>&1
rm -rf "${HERE}/ooa_prod"
mkdir -p "${HERE}/ooa_prod" && cp -a "${W}/." "${HERE}/ooa_prod/" && git add -A ooa_prod || { echo "ERROR - copy failed" >&2; exit 1; }
echo "ooa_prod/ is now ooa_prod ${SHORT} (${N} files, staged, not committed): git commit -m \"Resync: ooa_prod copy at ${SHORT}\""
