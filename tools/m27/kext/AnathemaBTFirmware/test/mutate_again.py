#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Mistakes put into btagain.h and btfw_settle_soon() one by one; test_again.c or test_settle.c has to notice each by a failed check"""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
A = [
    ('a->left = true;', ''),
    ('a->by = by;\n\ta->tries = 0;', 'a->by = by;'),
    ('a->times++;', ''),
    ('!by && ', ''),
    ('now - a->had < BTAGAIN_ECHO_MS', 'false'),
    ('now - a->had < BTAGAIN_ECHO_MS', 'true'),
    ('a->had = now; }', '(void)now; }'),
    ('a->had = now;\n', '(void)now;\n'),
    ('a->at = now;', ''),
    ('by ? 0 : BTAGAIN_UNKNOWN_MS', '0'),
    ('by ? 0 : BTAGAIN_UNKNOWN_MS', 'BTAGAIN_UNKNOWN_MS'),
    ('if (open)\n\t\ta->left = a->blind = false;', ''),
    ('off || alive || now < a->next', 'off || now < a->next'),
    ('off || alive || now < a->next', 'alive || now < a->next'),
    ('off || alive || now < a->next', 'off || alive'),
    ('if (a->times != times)\n\t\treturn;', ''),
    ('how == BTAGAIN_DONE || (', '('),
    ('++a->tries >= BTAGAIN_TRIES', 'false'),
    ('++a->tries >= BTAGAIN_TRIES', 'true'),
    ('10u << a->tries', '0'),
    ('10u << a->tries', '1000u << a->tries'),
    ('a->slows >= BTAGAIN_SLOWS', 'false'),
    (' && now - a->slow < BTAGAIN_REST_MS', ''),
    ('now - since < BTAGAIN_SLOW_MS', 'false'),
    ('now - since < BTAGAIN_SLOW_MS', 'true'),
    ('a->slows && now - a->slow < BTAGAIN_SOON_AFTER_MS', 'a->slows'),
    ('\t\ta->slow = now;', ''),
    ('{ a->left = a->blind = a->busy = false; a->had', '{ a->blind = a->busy = false; a->had'),
    ('{ a->left = a->blind = a->busy = false; a->had', '{ a->left = a->busy = false; a->had'),
    ('a->blind || now - a->had', 'now - a->had'),
    ('if (open)\n\t\ta->left = a->blind = false;', 'if (open)\n\t\ta->left = false;'),
    ('a->blind = !a->by;', 'a->blind = false;'),
    ('a->busy || ', ''),
    ('a->busy = true;', '(void)a;'),
    ('\ta->busy = false;\n', ''),
    ('a->blind = !a->by;', 'a->blind = true;'),
    ('now - a->at < BTAGAIN_QUICK_FOR_MS', 'false'),
    ('now - a->at < BTAGAIN_QUICK_FOR_MS', 'true'),
    ('< BTAGAIN_FIRST_MS ? BTAGAIN_SOON_MS : BTAGAIN_LATE_MS', '< BTAGAIN_FIRST_MS ? BTAGAIN_LATE_MS : BTAGAIN_SOON_MS'),
]
S = [
    ('settle(b, waits, 3, 250)', '0'),
    ('settle(b, waits, 3, 250)', 'settle(b, waits, 1, 250)'),
    ('{ 250, 500, 1000 }', '{ 2000, 2000, 2000 }'),
    ('while (i && (now', 'while (0 && (now'),
    ('while (i && (now', 'while ((now'),
    ('n == 6 && b->evt[0] == 0x0e && b->evt[1] == 4 && b->evt[3] == cmd[0] && b->evt[4] == cmd[1]', 'n > 0'),
]
missed = 0
with tempfile.TemporaryDirectory() as t:
    shutil.copytree(os.path.join(HERE, '..'), os.path.join(t, 'k'), ignore=shutil.ignore_patterns('*.kext', 'qemu'))
    for name, prog, muts in ('btagain.h', 'test_again.c', A), ('btfw.c', 'test_settle.c', S):
        f = os.path.join(t, 'k', name); src = open(f).read(); d = os.path.join(t, 'k', 'test')
        for a, b in [('', '')] + muts:
            assert src.count(a) == 1 or not a, (a, src.count(a))
            open(f, 'w').write(src.replace(a, b) if a else src)
            exe = os.path.join(t, 'x')
            cc = [os.environ.get('CC', 'gcc'), '-w', '-o', exe, os.path.join(d, prog)]
            if prog == 'test_settle.c': cc += [os.path.join(d, 'model.c')] + [os.path.join(d, '..', x + '.c') for x in ('btfw', 'btfw_intel', 'btfw_rtl', 'btfw_mtk', 'btfw_qca')]
            subprocess.run(cc, check=True)
            try: r = subprocess.run([exe], capture_output=True, timeout=20).returncode
            except subprocess.TimeoutExpired: r = 0; print("time-out")     # a time-out is no check that failed
            if (r == 1) != bool(a):
                missed += 1; print('NOT NOTICED' if a else 'FAILS UNCHANGED', r, repr(a[:70]), '->', repr(b[:70]))
        open(f, 'w').write(src)
print(f'again: {len(A) + len(S)} mistakes, {missed} not noticed')
sys.exit(bool(missed))
