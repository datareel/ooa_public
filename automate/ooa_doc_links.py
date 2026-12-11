#!/usr/bin/env python3
# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""ooa_doc_links.py [ROOT]: check the relative links (and #anchors) of every Markdown file under ROOT (default this
checkout), skipping cpp/3plibs and build folders. Prints each broken link; exit 0 when there are none."""
import os
import re
import sys

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..'))
SKIP = ('ooa_prod/cpp/3plibs', 'ooa_prod/cpp/build', 'cpp/build', '.git')
LINK = re.compile(r'!?\[[^\]]*\]\(([^)\s]+)\)')


def slug(heading):
    s = heading.strip().lower()
    s = re.sub(r'[^\w\- ]', '', s)
    return s.replace(' ', '-')


def anchors(path):
    out, fence = set(), False
    for line in open(path, encoding='utf-8'):
        if line.startswith('```'):
            fence = not fence
        if not fence and line.startswith('#'):
            out.add(slug(line.lstrip('#')))
    return out


def main():
    bad = checked = 0
    for dirpath, dirs, files in os.walk(ROOT):
        rel = os.path.relpath(dirpath, ROOT)
        if any(rel == s or rel.startswith(s + '/') for s in SKIP):
            dirs[:] = []
            continue
        for f in files:
            if not f.endswith('.md'):
                continue
            path = os.path.join(dirpath, f)
            fence = False
            for n, line in enumerate(open(path, encoding='utf-8'), 1):
                if line.startswith('```'):
                    fence = not fence
                if fence or line.startswith('    '):
                    continue
                for target in LINK.findall(line):
                    if re.match(r'^[a-z]+:', target):
                        continue
                    checked += 1
                    file_part, _, anchor = target.partition('#')
                    dest = os.path.normpath(os.path.join(dirpath, file_part)) if file_part else path
                    if not os.path.exists(dest):
                        print(f'{os.path.relpath(path, ROOT)}:{n}: missing {target}')
                        bad += 1
                    elif anchor and dest.endswith('.md') and anchor not in anchors(dest):
                        print(f'{os.path.relpath(path, ROOT)}:{n}: no heading #{anchor} in {os.path.relpath(dest, ROOT)}')
                        bad += 1
    print(f'{checked} links checked, {bad} broken')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
