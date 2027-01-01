import struct, hashlib
out = open(r'C:\Users\user\m27\usb-verify.txt', 'w')
def log(*a): print(*a, file=out, flush=True)
whole = open(r'C:\Users\user\m27\usb-esp.img','rb').read()
bs = whole[:512]
spc = bs[13]; rsvd = struct.unpack_from('<H',bs,14)[0]; nfat = bs[16]
fatsz = struct.unpack_from('<I',bs,36)[0]; rootclus = struct.unpack_from('<I',bs,44)[0]
fat = whole[rsvd*512: rsvd*512+nfat*fatsz*512]
data_off = rsvd*512 + nfat*fatsz*512
def ent(i): return struct.unpack_from('<I', fat, i*4)[0] & 0x0FFFFFFF
def clus(x): return whole[data_off+(x-2)*spc*512: data_off+(x-2)*spc*512+spc*512]
def listdir(c):
    data=b''; x=c
    while 2 <= x < 0x0FFFFFF0:
        data += clus(x); x = ent(x)
    ents=[]; lfn={}
    for i in range(0,len(data),32):
        e=data[i:i+32]
        if e[0]==0: break
        if e[0]==0xE5: lfn={}; continue
        if e[11]==0x0F:
            lfn[e[0]&0x1F]=(e[1:11]+e[14:26]+e[28:32]).decode('utf-16-le',errors='ignore'); continue
        name=''.join(lfn[s] for s in sorted(lfn)).split('\x00')[0] if lfn else e[0:8].decode(errors='ignore').rstrip()
        cl=(struct.unpack_from('<H',e,20)[0]<<16)|struct.unpack_from('<H',e,26)[0]
        ents.append((name,e[11],cl,struct.unpack_from('<I',e,28)[0])); lfn={}
    return ents
files=[]
def walk(c, prefix):
    for name,attr,cl,size in listdir(c):
        if name in ('.','..'): continue
        p = prefix+'/'+name
        if attr & 0x08: continue
        if attr & 0x10: walk(cl,p)
        else: files.append((p,cl,size))
walk(rootclus,'')
log('total files:', len(files))
def read(c,size):
    chunks=[]; x=c
    while len(chunks)*spc*512 < size:
        chunks.append(clus(x)); x = ent(x)
        if not (2 <= x < 0x0FFFFFF0): break
    return b''.join(chunks)[:size]
want_boot = '6d2b1cd3636950e397fd45ff11e12e786737ce763369b50147aafd6037359f94'
for p,c,s in files:
    if s > 1000000 or 'IMAGE-ID' in p or 'CMDLINE' in p:
        log(s, p)
    if 'BOOTX64' in p:
        h = hashlib.sha256(read(c,s)).hexdigest()
        log('BOOTX64 sha256:', h)
        log('BOOTX64 matches custom build:', h == want_boot)
    if p.endswith('wifi.sqfs'):
        log('wifi.sqfs sha256:', hashlib.sha256(read(c,s)).hexdigest())
    if 'IMAGE-ID' in p: log('IMAGE-ID:', read(c,s))
    if 'CMDLINE' in p: log('CMDLINE:', read(c,s))
log('DONE')
