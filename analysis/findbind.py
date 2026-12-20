import struct,sys
p=sys.argv[1]
d=open(p,'rb').read()
pe=struct.unpack_from('<I',d,0x3c)[0]
magic=struct.unpack_from('<H',d,pe+24)[0]
imgbase=struct.unpack_from('<Q',d,pe+24+24)[0]
nsec=struct.unpack_from('<H',d,pe+6)[0]
optsz=struct.unpack_from('<H',d,pe+20)[0]
secs=[]
so=pe+24+optsz
for i in range(nsec):
    b=so+i*40
    name=d[b:b+8].rstrip(b'\0').decode()
    vsz,va,rsz,ro=struct.unpack_from('<IIII',d,b+8)
    secs.append((name,va,vsz,ro,rsz))
def off2va(o):
    for name,va,vsz,ro,rsz in secs:
        if ro<=o<ro+rsz: return va+(o-ro)
    return None
def va2off(v):
    for name,va,vsz,ro,rsz in secs:
        if va<=v<va+max(vsz,rsz): return ro+(v-va)
    return None
# data dirs
dd=pe+24+112 if magic==0x20b else pe+24+96
imp_rva,imp_sz=struct.unpack_from('<II',d,dd+8)
o=va2off(imp_rva)
while True:
    ilt,ts,fc,name_rva,iat=struct.unpack_from('<IIIII',d,o)
    if name_rva==0: break
    no=va2off(name_rva); dll=d[no:d.index(b'\0',no)].decode()
    print('==',dll,'IAT rva',hex(iat),'-> file',hex(va2off(iat)))
    k=0; p2=va2off(ilt)
    while True:
        v=struct.unpack_from('<Q',d,p2)[0]
        if v==0: break
        if not (v>>63):
            n2=va2off(v&0xffffffff)+2
            nm=d[n2:d.index(b'\0',n2)].decode()
            print('   slot',k,'iat_rva',hex(iat+k*8),'name',nm)
        else:
            print('   slot',k,'ord',v&0xffff)
        k+=1; p2+=8
    o+=20
