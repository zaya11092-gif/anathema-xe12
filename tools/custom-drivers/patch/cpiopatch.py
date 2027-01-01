import sys, os, stat
sys.path.insert(0, r'C:\Users\user\m27')
from cpioall import CpioAll

class Patcher:
    def __init__(self, path):
        self.c = CpioAll(path)
        self.items = []
        for n, data in self.c.entries_all():
            # recover mode is lost in entries_all; re-parse from raw: easier to re-walk raw here
            self.items.append([n, data, None, None])
        # second pass to recover modes from the raw stream
        d = self.c.data
        import re
        pos = 0
        idx = 0
        pat = re.compile(b'070701')
        while True:
            m = pat.search(d, pos)
            if not m: break
            p = m.start()
            f = lambda i: int(d[p+6+i*8:p+14+i*8], 16)
            mode = f(1); namesize = f(11); fsize = f(6)
            name = d[p+110:p+110+namesize-1].decode('utf-8','replace')
            off = (p + 110 + namesize + 3) & ~3
            if name == 'TRAILER!!!':
                pos = (p + 110 + 3) & ~3
                continue
            self.items[idx][2] = mode
            idx += 1
            pos = (off + fsize + 3) & ~3
    def find(self, name):
        for it in self.items:
            if it[0] == name: return it
        return None
    def emit_all(self, newpath, filedata, ino_base=3000000):
        out = bytearray()
        def emit(name, mode, data, ino):
            namesize = len(name) + 1
            hdr = b'070701' + ''.join('%08X' % v for v in [ino, mode, 0, 0, 1, 0, len(data), 0,0,0,0, namesize, 0]).encode()
            out.extend(hdr); out.extend(name.encode()); out.append(0)
            while len(out) % 4: out.append(0)
            out.extend(data)
            while len(out) % 4: out.append(0)
        ino = ino_base
        replaced = False
        for n, data, mode, _ in self.items:
            if n in filedata:
                emit(n, filedata[n][0], filedata[n][1], ino)
                replaced = True
            else:
                emit(n, mode if mode is not None else 0o100644, data, ino)
            ino += 1
        for n, (mode, data) in filedata.items():
            if not self.find(n):
                emit(n, mode, data, ino); ino += 1
        emit('TRAILER!!!', 0, b'', 0)
        open(newpath, 'wb').write(bytes(out))
        return len(out)
