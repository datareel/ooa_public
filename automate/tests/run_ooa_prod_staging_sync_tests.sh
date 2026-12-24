#!/bin/bash
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.
#
# ooa_prod_staging_sync.sh on a made-up PROD repo and name list (scratch only): names replaced, a name left refused,
# file names renamed, a binary refused, a group-readable list refused, the dry run writes nothing, ooa_prod's broker code refused
# unless export-ignored.
set -u
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
W=$(mktemp -d); trap 'rm -rf "${W}"' EXIT
pass=0; fail=0
ok() { echo "ok   $1"; pass=$((pass + 1)); }
no() { echo "FAIL $1"; fail=$((fail + 1)); }
mkdir -p ${W}/prod/automate ${W}/pub/automate ${W}/pub/ooa_prod
git -C ${W}/prod init -q && git -C ${W}/prod config user.email t@t && git -C ${W}/prod config user.name t
printf 'core OWNERX on HOSTY\n' > ${W}/prod/a.txt; mkdir -p ${W}/prod/docs; printf 'see [x](OWNERX_core.md)\n' > ${W}/prod/docs/OWNERX_core.md; printf 'x\n' > ${W}/prod/automate/drsecrets.sh
printf 'OOA\nCopyright\n\nPRIVATE REPOSITORY\nprivate text\n\nGPL text\n' > ${W}/prod/NOTICE
printf '# t\n\n<!-- private -->\nprivate\n<!-- /private -->\n## Docs\n' > ${W}/prod/README.md
git -C ${W}/prod add -A && git -C ${W}/prod commit -qm one
cp ${HERE}/automate/ooa_prod_staging_sync.sh ${W}/pub/automate/
printf '# test\nOWNERX\tpersonal\nHOSTY\tprimary-host\n' > ${W}/names; chmod 600 ${W}/names
printf '{}' > ${W}/cuts; chmod 600 ${W}/cuts
S=${W}/pub/automate/ooa_prod_staging_sync.sh
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1 && [ ! -e ${W}/pub/ooa_prod/a.txt ] && ok "dry run writes nothing" || no "dry run"
git -C ${W}/pub init -q
${S} --run --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1 && [ "$(cat ${W}/pub/ooa_prod/a.txt)" = "core personal on primary-host" ] \
    && [ ! -e ${W}/pub/ooa_prod/automate/drsecrets.sh ] && [ ! -e ${W}/pub/ooa_prod/docs/OWNERX_core.md ] \
    && [ "$(cat ${W}/pub/ooa_prod/docs/personal_core.md)" = "see [x](personal_core.md)" ] && ok "names replaced in text and file names, drsecrets.sh left out" || no "replace: $(cat ${W}/o)"
printf 'OWNERX\t\n' > ${W}/bad; chmod 600 ${W}/bad
printf 'OWN\tOWNERX-again\n' > ${W}/loop; chmod 600 ${W}/loop
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/loop > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "still holds a listed name" ${W}/o && ok "a name left after the rules: refused" || no "left: $(cat ${W}/o)"
chmod 644 ${W}/names
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "owner-only" ${W}/o && ok "a list others can read: refused" || no "mode"
chmod 600 ${W}/names
printf '\177ELF....' > ${W}/prod/prog; git -C ${W}/prod add prog && git -C ${W}/prod commit -qm bin
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "REFUSED binary prog" ${W}/o && ok "a binary: refused" || no "binary"
[ "$(cat ${W}/pub/ooa_prod/NOTICE)" = "$(printf 'OOA\nCopyright\n\nGPL text')" ] && [ "$(cat ${W}/pub/ooa_prod/README.md)" = "$(printf '# t\n\n## Docs')" ] \
    && ok "private-repository notes stripped from NOTICE and README.md" || no "private strip: $(cat ${W}/pub/ooa_prod/NOTICE)"
git -C ${W}/prod rm -q prog && git -C ${W}/prod commit -qm nobin
mkdir -p ${W}/pub/automate/public_copy; printf 'generic\n' > ${W}/pub/automate/public_copy/a.txt; printf 'x\n' > ${W}/pub/automate/public_copy/README.md
${S} --run --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1 && [ "$(cat ${W}/pub/ooa_prod/a.txt)" = "generic" ] \
    && ok "public_copy/ replaces the internal file" || no "public_copy: $(cat ${W}/o)"
printf 'y\n' > ${W}/pub/automate/public_copy/nothere.txt
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "replaces nothing" ${W}/o && ok "a public_copy file with no target: refused" || no "public_copy stray: $(cat ${W}/o)"
rm -f ${W}/pub/automate/public_copy/nothere.txt
printf '# g\n\nkeep\n<!-- private -->\ninternal\n<!-- /private -->\n' > ${W}/prod/docs/guide.md
printf 'x\n' > ${W}/prod/automate/ooa_agent_gemini.py
printf '{\n  "traders": [\n    {\n      "name": "a"\n    },\n    {\n      "name": "g",\n      "model": {\n        "command": [\n          "{repo}/automate/ooa_agent_gemini.py"\n        ]\n      }\n    }\n  ]\n}\n' > ${W}/prod/automate/ooa_traders.example.json
git -C ${W}/prod add -A && git -C ${W}/prod commit -qm plug
${S} --run --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1 && [ "$(cat ${W}/pub/ooa_prod/docs/guide.md)" = "$(printf '# g\n\nkeep')" ] \
    && [ ! -e ${W}/pub/ooa_prod/automate/ooa_agent_gemini.py ] \
    && [ "$(cat ${W}/pub/ooa_prod/automate/ooa_traders.example.json)" = "$(printf '{\n  "traders": [\n    {\n      "name": "a"\n    }\n  ]\n}')" ] \
    && ok "private blocks of any .md stripped; the Gemini plug-in and its preset left out" || no "md / plug-in: $(cat ${W}/o)"
# ooa_prod's private broker code (review 12/10 item 13): refused when git archive brings it, fine when export-ignored
for b in cpp/src/broker/broker.cpp python/ooa_broker/ooa_broker/bridge.py docs/brokers.md; do
    mkdir -p "${W}/prod/$(dirname ${b})"; printf 'x\n' > "${W}/prod/${b}"
    git -C ${W}/prod add -A && git -C ${W}/prod commit -qm "broker ${b}"
    ${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "REFUSED - ooa_prod's broker code" ${W}/o \
        && ok "broker code ${b}: refused" || no "broker ${b}: $(cat ${W}/o)"
    git -C ${W}/prod rm -rq "${b}" && git -C ${W}/prod commit -qm "no ${b}"
done
mkdir -p ${W}/prod/cpp/src/broker ${W}/prod/python/ooa_broker; printf 'x\n' > ${W}/prod/cpp/src/broker/broker.cpp
printf 'x\n' > ${W}/prod/python/ooa_broker/bridge.py; printf 'x\n' > ${W}/prod/docs/brokers.md
printf 'cpp/src/broker export-ignore\npython/ooa_broker export-ignore\ndocs/brokers.md export-ignore\n' > ${W}/prod/.gitattributes
git -C ${W}/prod add -A && git -C ${W}/prod commit -qm "broker, export-ignored"
${S} --run --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1 && [ ! -e ${W}/pub/ooa_prod/cpp/src/broker ] \
    && [ ! -e ${W}/pub/ooa_prod/python/ooa_broker ] && [ ! -e ${W}/pub/ooa_prod/docs/brokers.md ] \
    && ok "broker code export-ignored: left out, the copy runs" || no "export-ignored broker: $(cat ${W}/o)"
# The cut list: private parts inside public files
printf 'keep\n// secret start\nx\n// secret end\n}\ntail SECRETCORE-1\n' > ${W}/prod/part.txt; printf 'x\n' > ${W}/prod/docs/secret.md
git -C ${W}/prod add -A && git -C ${W}/prod commit -qm part
A='{"file": "part.txt", "from": "// secret start", "to": "// secret end", "plus": 1, "with": "// cut\n"}'
B='{"file": "part.txt", "from": "tail", "sub": ["SECRETCORE-1", "end"]}'
cuts() { printf '%s' "{\"drop\": [\"docs/secret.md\"], \"refuse\": [\"secretcore\"], \"cut\": [$1]}" > ${W}/cuts; }
cuts "${A}"
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "REFUSED part.txt:3 holds a private word" ${W}/o \
    && ok "a private word left in the copy: refused" || no "refuse word: $(cat ${W}/o)"
cuts "${A}, ${B}"
${S} --run --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1 && [ "$(cat ${W}/pub/ooa_prod/part.txt)" = "$(printf 'keep\n// cut\ntail end')" ] \
    && [ ! -e ${W}/pub/ooa_prod/docs/secret.md ] && ok "private parts cut, a private file left out" || no "cuts: $(cat ${W}/o)"
printf 'keep\n' > ${W}/prod/part.txt; git -C ${W}/prod add -A && git -C ${W}/prod commit -qm moved
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "REFUSED cut 1" ${W}/o \
    && ok "a cut that no longer matches: refused" || no "cut moved: $(cat ${W}/o)"
chmod 644 ${W}/cuts
${S} --prod ${W}/prod --cuts ${W}/cuts --names ${W}/names > ${W}/o 2>&1; [ $? -eq 1 ] && grep -q "owner-only" ${W}/o && ok "a cut list others can read: refused" || no "cuts mode"
echo "== ${pass} passed, ${fail} failed"
[ ${fail} -eq 0 ]
