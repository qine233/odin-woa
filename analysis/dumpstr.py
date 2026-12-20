import struct,sys
p,va,n=sys.argv[1],int(sys.argv[2],0),int(sys.argv[3],0)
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
raw=d[o:o+n]
print(raw.hex(' '))
try: print(repr(raw.decode('utf-16-le',errors='replace')))
except Exception as e: print(e)
