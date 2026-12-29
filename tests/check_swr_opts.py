#!/usr/bin/env python3
"""Checks that every getenv("SWR_...") in runtime/ is listed in runtime/swr_opts.c and that every listed variable is
still read somewhere. Run from the repository root: python3 tests/check_swr_opts.py"""
import os, re, sys
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'runtime')
used = set()
for d, _, files in os.walk(root):
    for f in files:
        if f.endswith(('.c', '.cpp', '.h', '.inc')) and f != 'swr_opts.c':
            used |= set(re.findall(r'getenv\("(SWR_[A-Z0-9_]+)"\)', open(os.path.join(d, f), errors='replace').read()))
table = set(re.findall(r"\{\s*\"(SWR_[A-Z0-9_]+)\"", open(os.path.join(root, 'swr_opts.c')).read()))
missing, unused = sorted(used - table), sorted(table - used)
for v in missing: print('not in swr_opts.c:', v)
for v in unused: print('in swr_opts.c but never read:', v)
print('%d variables, %s' % (len(table), 'OK' if not missing and not unused else 'MISMATCH'))
sys.exit(1 if missing or unused else 0)
