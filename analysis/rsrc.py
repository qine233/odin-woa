import struct,sys
p=sys.argv[1]
d=open(p,'rb').read()
pe=struct.unpack_from('<I',d,0x3c)[0]
nsec=struct.unpack_from('<H',d,pe+6)[0]
optsz=struct.unpack_from('<H',d,pe+20)[0]
base=struct.unpack_from('<Q',d,pe+24+24)[0]
dd=pe+24+(112 if struct.unpack_from('<H',d,pe+24)[0]==0x20b else 96)
rsrc_rva,rsrc_sz=struct.unpack_from('<II',d,dd+16)
secs=[];so=pe+24+optsz
for i in range(nsec):
    b=so+i*40
    vsz,rva,rsz,ro=struct.unpack_from('<IIII',d,b+8)
    secs.append((rva,vsz,ro,rsz))
def va2off(v):
    for rva,vsz,ro,rsz in secs:
        if rva<=v<rva+max(vsz,rsz): return ro+(v-rva)
print('rsrc rva',hex(rsrc_rva),'size',rsrc_sz)
if rsrc_rva==0:
    print('no resources'); sys.exit()
ro=va2off(rsrc_rva)
def walk(off, level, path):
    nnamed, nid = struct.unpack_from('<HH',d,ro+off+12)
    for i in range(nnamed+nid):
        e=ro+off+16+i*8
        name, offs = struct.unpack_from('<II',d,e)
        if name & 0x80000000:
            so2=ro+(name&0x7fffffff)
            ln=struct.unpack_from('<H',d,so2)[0]
            nm=d[so2+2:so2+2+ln*2].decode('utf-16-le')
        else: nm=name
        if offs & 0x80000000:
            walk(offs&0x7fffffff, level+1, path+[nm])
        else:
            doff=ro+offs
            data_rva,size,cp,_=struct.unpack_from('<IIII',d,doff)
            print('  '*level, 'path=', path+[nm], 'size',size)
walk(0,0,[])
