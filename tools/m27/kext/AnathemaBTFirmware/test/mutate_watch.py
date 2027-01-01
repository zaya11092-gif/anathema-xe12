#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Mistakes put into btwatch.h one by one; test_watch.c has to notice each"""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
M = [
    ('pid && pid == w->old && !w->late', 'false'),
    ('pid && pid == w->old && !w->late', 'pid && !w->late'),
    ('pid && pid == w->old && !w->late', 'pid && pid == w->old'),
    ('if (old)\n\t\topen = false;', ''),
    ('if (old && !other && !asleep', 'if (old && !asleep'),
    ('if (old && !other && !asleep', 'if (old && !other'),
    ('if (old && !other && !asleep', 'if (old && !other && !asleep && calm'),
    ('!asleep && now - came >= BTWATCH_OLD_MS', '!asleep'),
    ('return w->tries >= BTWATCH_TRIES && now - w->last < BTWATCH_REST_MS ? BTWATCH_WAIT : BTWATCH_ASK;', 'return BTWATCH_ASK;'),
    ('asleep = asleep || !calm;', ''),
    ('w->old = old;', 'w->old = 0;'),
    ('return w->old && !w->over && !w->tried && !w->late;', 'return false;'),
    ('return w->old && !w->over && !w->tried && !w->late;', 'return w->old;'),
    ('w->over = true;\n\t\tw->tries = 0;', 'w->over = true;'),
    ('if (!on || was) {', 'if (!on) {'),
    ('if (!on || was) {', 'if (0) {'),
]
src = open(os.path.join(HERE, '..', 'btwatch.h')).read()
missed = 0
with tempfile.TemporaryDirectory() as t:
    os.mkdir(os.path.join(t, 'test'))
    shutil.copy(os.path.join(HERE, 'test_watch.c'), os.path.join(t, 'test'))
    for a, b in [('', '')] + M:
        assert src.count(a) == 1 or not a, a
        open(os.path.join(t, 'btwatch.h'), 'w').write(src.replace(a, b) if a else src)
        exe = os.path.join(t, 'w')
        subprocess.run([os.environ.get('CC', 'gcc'), '-w', '-o', exe, os.path.join(t, 'test', 'test_watch.c')], check=True)
        try: r = subprocess.run([exe], capture_output=True, timeout=60).returncode
        except subprocess.TimeoutExpired: r = 1
        if (r == 0) != (not a):
            missed += 1; print('NOT NOTICED' if a else 'FAILS UNCHANGED', repr(a[:70]), '->', repr(b[:70]))
print(f'watch: {len(M)} mistakes, {missed} not noticed')
sys.exit(bool(missed))
