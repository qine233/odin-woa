import struct,sys
p,va,n=sys.argv[1],int(sys.argv[2],16),int(sys.argv[3],0)
d=open(p,'rb').read()
pe=struct.unpack_from('<I',d,0x3c)[0]
nsec=struct.unpack_from('<H',d,pe+6)[0]
optsz=struct.unpack_from('<H',d,pe+20)[0]
imgbase=struct.unpack_from('<Q',d,pe+24+24)[0]
secs=[]
so=pe+24+optsz
for i in range(nsec):
    b=so+i*40
    vsz,rva,rsz,ro=struct.unpack_from('<IIII',d,b+8)
    secs.append((rva,vsz,ro,rsz))
def va2off(v):
    r=v-imgbase
    for rva,vsz,ro,rsz in secs:
        if rva<=r<rva+max(vsz,rsz): return ro+(r-rva)
    return None
o=va2off(va)
print('file off',hex(o) if o is not None else None)
print(d[o:o+n].hex(' '))
for i in range(0,n,8):
    q=struct.unpack_from('<Q',d,o+i)[0]
    print(hex(va+i), hex(q))
