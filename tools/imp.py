#!/usr/bin/env python3
import struct,sys
P='out/odin-gpu-pkg/qcdxkm8350.sys'
d=open(P,'rb').read()
pe=struct.unpack_from('<I',d,0x3c)[0]
nsec=struct.unpack_from('<H',d,pe+6)[0]
optsz=struct.unpack_from('<H',d,pe+20)[0]
opt=pe+24
magic=struct.unpack_from('<H',d,opt)[0]
print('magic',hex(magic))
# data dirs offset depends on magic
dd = opt + (112 if magic==0x20b else 96)
imp_rva,imp_sz=struct.unpack_from('<II',d,dd+8)
print('imp rva',hex(imp_rva))
secs=[]
so=opt+optsz
for i in range(nsec):
    o=so+i*40
    name=d[o:o+8].rstrip(b'\0').decode()
    vsz,va,rsz,roff=struct.unpack_from('<IIII',d,o+8)
    secs.append((name,va,vsz,roff,rsz))
def r2o(rva):
    for name,sva,vsz,roff,rsz in secs:
        if sva<=rva<sva+max(vsz,rsz):
            return roff+(rva-sva)
    return None
def cstr(o):
    e=d.index(b'\0',o); return d[o:e].decode('latin1')
o=r2o(imp_rva)
iat={}
order=[]
while True:
    ilt,ts,fc,nameRva,first=struct.unpack_from('<IIIII',d,o)
    if nameRva==0: break
    dll=cstr(r2o(nameRva))
    t=r2o(ilt or first)
    idx=0
    while True:
        v=struct.unpack_from('<Q',d,t+idx*8)[0]
        if v==0: break
        if v>>63:
            nm='ord#%d'%(v&0xffff)
        else:
            nm=cstr(r2o(v)+2)
        va=first+idx*8
        iat[va]=(dll,nm)
        order.append((va,dll,nm))
        idx+=1
    o+=20
print(len(order),'imports')
for va,dll,nm in sorted(order):
    print('%08x  %-14s %s'%(va,dll,nm))
