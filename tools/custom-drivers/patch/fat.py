import struct, sys
class Fat:
    def __init__(self, imgpath, part_lba=2048):
        self.img = open(imgpath,'rb'); self.base = part_lba*512
        self.img.seek(self.base); bs = self.img.read(512)
        self.byts = struct.unpack_from('<H', bs, 11)[0]; self.spc = bs[13]
        rsvd = struct.unpack_from('<H', bs, 14)[0]; nfat = bs[16]
        fatsz = struct.unpack_from('<I', bs, 36)[0]; self.rootclus = struct.unpack_from('<I', bs, 44)[0]
        self.fat_off = self.base + rsvd*self.byts
        self.data_off = self.fat_off + nfat*fatsz*self.byts
        self.img.seek(self.fat_off); self.fat = self.img.read(fatsz*self.byts)
    def ent(self, i):
        return struct.unpack_from('<I', self.fat, i*4)[0] & 0x0FFFFFFF
    def chain(self, c):
        out=[]
        while 2 <= c < 0x0FFFFFF8:
            out.append(c); c = self.ent(c)
            if len(out) > 4_000_000: raise RuntimeError('fat loop')
        return out
    def read(self, c, size=None):
        data = b''
        for x in self.chain(c):
            self.img.seek(self.data_off + (x-2)*self.spc*self.byts)
            data += self.img.read(self.spc*self.byts)
        return data[:size] if size is not None else data
    def listdir(self, c):
        data = self.read(c); ents=[]; lfn={}
        for i in range(0, len(data), 32):
            e = data[i:i+32]
            if e[0] == 0: break
            if e[0] == 0xE5: lfn={}; continue
            if e[11] == 0x0F:
                seq = e[0] & 0x1F
                lfn[seq] = (e[1:11]+e[14:26]+e[28:32]).decode('utf-16-le', errors='ignore')
                continue
            name = ''.join(lfn[s] for s in sorted(lfn)).split('\x00')[0] if lfn else (e[0:8].decode(errors='ignore').rstrip() + ('.'+e[8:11].decode(errors='ignore').rstrip() if e[8:11].strip() else ''))
            clus = (struct.unpack_from('<H', e, 20)[0] << 16) | struct.unpack_from('<H', e, 26)[0]
            ents.append((name, e[11], clus if clus < len(self.fat)//4 else 0, struct.unpack_from('<I', e, 28)[0])); lfn={}
        return ents
    def walk(self):
        out=[]
        def rec(c, prefix):
            for name, attr, clus, size in self.listdir(c):
                if name in ('.','..'): continue
                p = prefix + '/' + name
                if attr & 0x08: continue
                if attr & 0x10: rec(clus, p)
                else: out.append((p, clus, size))
        rec(self.rootclus, '')
        return out
if __name__ == '__main__':
    f = Fat(sys.argv[1])
    mode = sys.argv[2]
    if mode == 'ls':
        for p,c,s in f.walk(): print(s, p)
    elif mode == 'get':
        for p,c,s in f.walk():
            if p == sys.argv[3].replace('/','/'):
                open(sys.argv[4],'wb').write(f.read(c, s)); print('ok', s); break
