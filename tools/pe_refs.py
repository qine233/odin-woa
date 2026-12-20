#!/usr/bin/env python3
import struct, sys
from capstone import *
from capstone.arm64 import *

class PE:
    def __init__(self, path):
        self.path=path
        self.raw=open(path,'rb').read()
        d=self.raw
        pe=struct.unpack_from('<I',d,0x3c)[0]
        nsec=struct.unpack_from('<H',d,pe+6)[0]
        opts=struct.unpack_from('<H',d,pe+20)[0]
        self.imagebase=struct.unpack_from('<Q',d,pe+24+24)[0]
        so=pe+24+opts
        self.secs=[]
        self.img=bytearray()
        maxend=0
        for i in range(nsec):
            nm=d[so:so+8].rstrip(b'\0').decode(errors='replace')
            vs,va,rs,ro=struct.unpack_from('<IIII',d,so+8)
            self.secs.append((nm,va,vs,ro,rs))
            maxend=max(maxend,va+max(vs,rs))
            so+=40
        self.img=bytearray(maxend)
        for nm,va,vs,ro,rs in self.secs:
            self.img[va:va+rs]=d[ro:ro+rs]
    def rva_of_off(self,off):
        for nm,va,vs,ro,rs in self.secs:
            if ro<=off<ro+rs: return va+(off-ro)
        return None
    def off_of_rva(self,rva):
        for nm,va,vs,ro,rs in self.secs:
            if va<=rva<va+max(vs,rs): return ro+(rva-va)
        return None
    def cstr(self,rva):
        e=self.img.find(b'\0',rva)
        return self.img[rva:e].decode(errors='replace')
    def u32(self,rva): return struct.unpack_from('<I',self.img,rva)[0]
    def u64(self,rva): return struct.unpack_from('<Q',self.img,rva)[0]

def code_secs(pe, names=None):
    if names is None: return [s for s in pe.secs if s[3] and not s[0].startswith('.pdata') and s[0] not in ('.rdata','.data','.rsrc','.reloc','DxKmdAto','PAGEDATA') or s[0] in ('PAGE',)]
    return [s for s in pe.secs if s[0] in names]

def find_adrp_add(pe, target_rva, secnames=('.text','PAGE','INIT')):
    md=Cs(CS_ARCH_ARM64, CS_MODE_ARM); md.detail=True; md.skipdata=True
    hits=[]
    for nm,va,vs,ro,rs in pe.secs:
        if nm not in secnames: continue
        code=bytes(pe.img[va:va+vs])
        last={}
        for ins in md.disasm(code, va):
            if ins.id==ARM64_INS_ADRP:
                reg=ins.operands[0].reg
                imm=ins.operands[1].imm
                last[reg]=imm
            elif ins.id==ARM64_INS_ADD:
                ops=ins.operands
                if len(ops)>=3 and ops[2].type==ARM64_OP_IMM:
                    src=ops[1].reg; dst=ops[0].reg
                    base=last.get(src)
                    if base is not None and base+ops[2].imm==target_rva:
                        hits.append(ins.address)
            elif ins.id in (ARM64_INS_LDR,) and len(ins.operands)>=2 and ins.operands[1].type==ARM64_OP_MEM:
                # adrp+ldr reg, [reg, #imm]
                m=ins.operands[1].mem
                base=last.get(m.base)
                if base is not None and base+m.disp==target_rva:
                    hits.append(ins.address)
    return hits

def dis(pe, start_rva, n=40, secnames=('.text','PAGE','INIT')):
    md=Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    code=bytes(pe.img[start_rva:start_rva+n*4])
    out=[]
    for i,ins in enumerate(md.disasm(code, start_rva)):
        if i>=n: break
        out.append(f'{ins.address:x}: {ins.mnemonic:8} {ins.op_str}')
    return '\n'.join(out)

def find_imm(pe, val, secnames=('.text','PAGE','INIT')):
    pat=struct.pack('<I',val&0xffffffff)
    hits=[]
    for nm,va,vs,ro,rs in pe.secs:
        if nm not in secnames: continue
        data=bytes(pe.img[va:va+vs])
        i=0
        while True:
            i=data.find(pat,i)
            if i<0: break
            hits.append(va+i); i+=1
    return hits

def decode_mov32(pe, val, secnames=('.text','PAGE','INIT')):
    # find instructions that produce a 32-bit value via movz/movn/movk sequences (naive: print any MOV imm == val)
    md=Cs(CS_ARCH_ARM64, CS_MODE_ARM); md.skipdata=True
    hits=[]
    for nm,va,vs,ro,rs in pe.secs:
        if nm not in secnames: continue
        code=bytes(pe.img[va:va+vs])
        for ins in md.disasm(code, va):
            if ins.id==ARM64_INS_MOV and len(ins.operands)>=2 and ins.operands[1].type==ARM64_OP_IMM:
                if (ins.operands[1].imm & 0xffffffff)==val:
                    hits.append((ins.address, ins.mnemonic+' '+ins.op_str))
    return hits

def find_callers(pe, target_rva, secnames=('.text','PAGE','INIT')):
    md=Cs(CS_ARCH_ARM64, CS_MODE_ARM); md.detail=True; md.skipdata=True
    hits=[]
    for nm,va,vs,ro,rs in pe.secs:
        if nm not in secnames: continue
        code=bytes(pe.img[va:va+vs])
        for ins in md.disasm(code, va):
            if ins.id in (ARM64_INS_B, ARM64_INS_BL) and ins.operands and ins.operands[0].type==ARM64_OP_IMM:
                if ins.operands[0].imm==target_rva:
                    hits.append((ins.address, ins.mnemonic))
    return hits

if __name__=='__main__':
    cmd=sys.argv[1]
    pe=PE(sys.argv[2])
    if cmd=='strings_off':
        # print rva for string at file offset
        for a in sys.argv[3:]:
            off=int(a,16); rva=pe.rva_of_off(off)
            print(hex(off), '->', hex(rva) if rva else None, repr(pe.cstr(rva)) if rva else '')
    elif cmd=='refs':
        tgt=pe.rva_of_off(int(sys.argv[3],16)) if sys.argv[3].startswith('off:') is False and len(sys.argv[3]) else None
    elif cmd=='rref':
        rva=int(sys.argv[3],16)
        hits=find_adrp_add(pe,rva)
        for h in hits:
            print('REF', hex(h)); print(dis(pe,h-0x20,28)); print('---')
    elif cmd=='strref':
        off=int(sys.argv[3],16); rva=pe.rva_of_off(off)
        print('STRING_RVA', hex(rva), repr(pe.cstr(rva)))
        for h in find_adrp_add(pe,rva):
            print('REF', hex(h)); print(dis(pe,h-0x30,36)); print('---')
    elif cmd=='mov':
        for a,t in decode_mov32(pe,int(sys.argv[3],16)): print(hex(a), t)
        for a,t in decode_mov32(pe,(~int(sys.argv[3],16))&0xffffffff): print('MOVN?',hex(a),t)
    elif cmd=='callers':
        for a,t in find_callers(pe,int(sys.argv[3],16)): print(hex(a), t)
    elif cmd=='imm':
        print([hex(x) for x in find_imm(pe,int(sys.argv[3],16))])
