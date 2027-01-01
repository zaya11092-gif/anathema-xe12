#!/usr/bin/env python3
"""mutants.py: the driver with one deliberate mistake at a time. test.sh has to notice every one. Not in the list, because no test
of ours shows them: the second thread_call_cancel_wait in quit() (a race of a few instructions), and "aborting" (only a log line)."""
import os, subprocess, sys, tempfile
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
text = open(here + '/AnathemaUSBTrackpad.cpp').read()
M = [
 ('cannot be switched off', '!anxOff("usbtrackpad") && ', ''),
 ('a finger that only comes near is a touch', 'if (p.near && !f.button && !holds(p.id)) continue;', ''),
 ('a finger that is down leaves when the pad calls it near', ' && !holds(p.id)) continue;', ') continue;'),
 ('a press by a near finger is lost', 'if (p.near && !f.button &&', 'if (p.near &&'),
 ('silence never lifts', 'const bool quiet = down &&', 'const bool quiet = false && down &&'),
 ('silence lifts at once', 'kQuietMs = 100,', 'kQuietMs = 5,'),
 ("silence by the pad's clock is not seen", 'if (about.timed && (uint16_t)', 'if (0 && (uint16_t)'),
 ('no last word when it is pulled out', 'willTerminate(IOService *provider, IOOptionBits options) override {\n        hush();', 'willTerminate(IOService *provider, IOOptionBits options) override {'),
 ('fingers after a refused switch do not count', '        fingers = true;                 //', '        //'),
 ('a refused switch is not tried again', '        if (!fingers) wake(kFirstPauseMs);', ''),
 ('the pipe is taken as it was left', '        afresh();       //', '        //'),
 ('no clearing of a halt', 'if (pipe->clearStall(true) != kIOReturnSuccess) pipe->clearStall(false);', ''),
 ('a refused clear is the end', 'pipe->clearStall(true) != kIOReturnSuccess', 'pipe->clearStall(true) == 12345'),
 ('pauses do not grow', 'return t < 6 ?', 't < 0 ?'.replace('t <', 'return t <')),
 ('no letting go on an error', '        letUp();\n        if (errors++', '        if (errors++'),
 ('no letting go before sleep', '            me->asleep = true;\n            me->letUp();', '            me->asleep = true;'),
 ('reads on in sleep', 'const bool go = !over && !asleep &&', 'const bool go = !over &&'),
 ('not switched again after sleep', '            me->fingers = false;        // who', '            // who'),
 ('the read is not begun again after sleep', '            me->broken = true;                  // the', '            // the'),
 ('odd reports are never too many', 'const bool lost = me->odd >= kOddOnes;', 'const bool lost = false;'),
 ('unloading ends it only in stop, under the loop', '        quit(p && !p->isInactive());\n        return IOService::terminate', '        return IOService::terminate'),
 ('no mouse again after unloading', 'quit(p && !p->isInactive());', 'quit(false);'),
 ('interface left open when it goes', '        if (!ender || ended || thread_call_enter(ender)) release();     // true', '        release();     // true'),
 ('pulled out it waits under the loop', '        if (!ender || ended || thread_call_enter(ender)) release();     // true', '        quit(false); release();     // true'),
 ('ended twice', '        if (ended) { IOLockUnlock(life); return; }\n', ''),
 ('the end does not wait for the start', '        IOLockLock(life);\n        const bool ok = !ended && begin(static_cast<IOUSBHostInterface *>(provider));\n        IOLockUnlock(life);', '        const bool ok = begin(static_cast<IOUSBHostInterface *>(provider));'),
 ('a device is shown although the pad is gone', '        if (over) return false;                 // pulled', '        // pulled'),
 ('no aborting at the end', '        if (pipe) pipe->abort(IOUSBHostIOSource::kAbortSynchronous, kIOReturnAborted);\n', ''),
 ('no word about sleep any more, but asked for', 'if (power) { power->remove(); power = nullptr; }', ''),
 ('buffer of odd size', 'size = (about.longest + packet - 1) / packet * packet;', 'size = about.longest;'),
 ('fingers without numbers', 'if (!about.numbered) follow.take(about, &f);', ''),
 ('no memory for the buffer', '        if (!buffer) return false;\n', ''),
 ('two reads at once', '!broken && !reading;', '!broken;'),
]
want = sys.argv[1:]
missed = 0
for name, a, b in M:
    if want and not any(w in name for w in want): continue
    if text.count(a) != 1: print('CANNOT BE MADE:', name, text.count(a)); missed += 1; continue
    with tempfile.NamedTemporaryFile('w', suffix='.cpp') as f:
        f.write(text.replace(a, b)); f.flush()
        try: r = subprocess.run(['bash', here + '/test.sh'], env={**os.environ, 'SRC': f.name}, capture_output=True, text=True, timeout=400)
        except subprocess.TimeoutExpired: print('noticed (stands still):', name); continue
    out = r.stdout + r.stderr
    if 'error generated' in out or 'errors generated' in out: print('DOES NOT COMPILE:', name); missed += 1; continue
    why = next((l.strip() for l in out.splitlines() if l.startswith('  line ') or 'ERROR: ' in l or ' calls left' in l or 'runtime error' in l), 'rc %d' % r.returncode)
    print(('noticed: ' if r.returncode else 'MISSED: ') + name + ('  [' + why[:90] + ']' if r.returncode else '')); missed += not r.returncode
    sys.stdout.flush()
print('%d missed' % missed)
sys.exit(missed != 0)
