import sys
sys.path.insert(0, r'C:\Users\user\m27')
from cpio import Cpio
import re
class CpioAll(Cpio):
    def entries_all(self):
        d = self.data
        pos = 0
        while True:
            m = re.compile(b'070701').search(d, pos)
            if not m: return
            start = m.start()
            if start > 0 and d[start-110:start] == b'\x00'*110 and False: pass
            # parse header at start
            p = start
            f = lambda i: int(d[p+6+i*8:p+14+i*8], 16)
            namesize = f(11); fsize = f(6)
            name = d[p+110:p+110+namesize-1].decode('utf-8','replace')
            off = (p + 110 + namesize + 3) & ~3
            if name == 'TRAILER!!!':
                pos = start + 110  # skip trailer, search next archive
                pos = (pos + 3) & ~3
                continue
            data = d[off:off+fsize]
            nxt = (off + fsize + 3) & ~3
            yield (name, data)
            pos = nxt
if __name__ == '__main__':
    c = CpioAll(sys.argv[1])
    cmd = sys.argv[2]
    if cmd == 'ls':
        pat = sys.argv[3] if len(sys.argv) > 3 else ''
        for n, data in c.entries_all():
            if pat in n: print(len(data), n)
    elif cmd == 'get':
        want = sys.argv[3]
        for n, data in c.entries_all():
            if n == want:
                open(sys.argv[4],'wb').write(data); print('ok', len(data)); break
        else: print('not found')
    elif cmd == 'put':
        want = sys.argv[3]
        new = open(sys.argv[4],'rb').read()
        # rebuild whole cpio with replacement
        out = bytearray()
        def emit(name, mode, data, ino):
            namesize = len(name) + 1
            hdr = b'070701' + ''.join('%08X' % v for v in [ino, mode, 0, 0, 1, 0, len(data), 0,0,0,0, namesize, 0]).encode()
            out.extend(hdr); out.extend(name.encode()); out.append(0)
            while len(out) % 4: out.append(0)
            out.extend(data)
            while len(out) % 4: out.append(0)
        ino = 3000000; replaced = False
        for n, data in c.entries_all():
            if n == want:
                emit(n, 0o100755, new, ino); replaced = True
            else:
                emit(n, 0o100755 if False else 0o100644, data, ino)
            ino += 1
        if not replaced:
            emit(want, 0o100644, new, ino)
        emit('TRAILER!!!', 0, b'', 0)
        open(sys.argv[5],'wb').write(bytes(out))
        print('written', len(out), 'replaced', replaced)
