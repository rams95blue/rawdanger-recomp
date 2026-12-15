#!/usr/bin/env python3
"""A VU microcode disassembler (upper and lower units, I immediates): python tools/rd_vudis.py CODE.bin START_HEX COUNT.
CODE.bin: 16 KiB of VU1 program memory, e.g. the tail of a PS2_DUMP_VU1_ENTRY dump (docs/MODELS.md)."""
import struct, sys
BC='xyzw'
def dest(w): return ''.join(c for i,c in enumerate('xyzw') if w>>(24-i)&1)
U={0x1c:'mulq',0x1d:'maxi',0x1e:'muli',0x1f:'minii',0x20:'addq',0x21:'maddq',0x22:'addi',0x23:'maddi',0x24:'subq',0x25:'msubq',0x26:'subi',0x27:'msubi',
   0x28:'add',0x29:'madd',0x2a:'mul',0x2b:'max',0x2c:'sub',0x2d:'msub',0x2e:'opmsub',0x2f:'mini'}
S={0x1c:'mulaq',0x1d:'abs',0x1e:'mulai',0x1f:'clip',0x20:'addaq',0x21:'maddaq',0x22:'addai',0x23:'maddai',0x24:'subaq',0x25:'msubaq',0x26:'subai',0x27:'msubai',0x28:'adda',0x29:'madda',0x2a:'mula',0x2c:'suba',0x2d:'msuba',0x2e:'opmula',0x2f:'nop'}
def upper(w):
    op=w&0x3f; d=dest(w); ft=(w>>16)&31; fs=(w>>11)&31; fd=(w>>6)&31
    if op<0x3c:
        if op<0x1c:
            name=['add','sub','madd','msub','max','mini','mul'][op>>2]+BC[op&3]
            return f'{name}.{d} vf{fd}, vf{fs}, vf{ft}{BC[op&3]}'
        return f'{U.get(op,"?%x"%op)}.{d} vf{fd}, vf{fs}, vf{ft}'
    sp=((w>>6)&31)<<2 | (w&3)
    if sp<0x10: name=['adda','suba','madda','msuba'][sp>>2]+BC[sp&3]; return f'{name}.{d} acc, vf{fs}, vf{ft}{BC[sp&3]}'
    if 0x10<=sp<0x14: return f'itof{[0,4,12,15][sp-0x10]}.{d} vf{ft}, vf{fs}'
    if 0x14<=sp<0x18: return f'ftoi{[0,4,12,15][sp-0x14]}.{d} vf{ft}, vf{fs}'
    if 0x18<=sp<0x1c: return f'mula{BC[sp&3]}.{d} acc, vf{fs}, vf{ft}{BC[sp&3]}'
    return f'{S.get(sp,"?s%x"%sp)}.{d} vf{fs}, vf{ft}'
L0={0x00:'lq',0x01:'sq',0x04:'ilw',0x05:'isw',0x08:'iaddiu',0x09:'isubiu',0x11:'fcset',0x12:'fcand',0x13:'fcor',0x14:'fseq',0x15:'fsset',0x16:'fsand',0x17:'fsor',0x18:'fmeq',0x1a:'fmand',0x1b:'fmor',0x1c:'fcget',0x20:'b',0x21:'bal',0x24:'jr',0x25:'jalr',0x28:'ibeq',0x29:'ibne',0x2c:'ibltz',0x2d:'ibgtz',0x2e:'iblez',0x2f:'ibgez'}
L1={0x30:'iadd',0x31:'isub',0x32:'iaddi',0x34:'iand',0x35:'ior'}
L2={0x0c:'move',0x0d:'mr32',0x34:'lqi',0x35:'sqi',0x36:'lqd',0x37:'sqd',0x38:'div',0x39:'sqrt',0x3a:'rsqrt',0x3b:'waitq',0x3c:'mtir',0x3d:'mfir',0x3e:'ilwr',0x3f:'iswr',0x40:'rnext',0x41:'rget',0x42:'rinit',0x43:'rxor',0x64:'mfp',0x68:'xtop',0x69:'xitop',0x6c:'xgkick',0x70:'esadd',0x71:'ersadd',0x72:'eleng',0x73:'erleng',0x74:'eatanxy',0x75:'eatanxz',0x76:'esum',0x78:'esqrt',0x79:'ersqrt',0x7a:'ercpr',0x7b:'waitp',0x7c:'esin',0x7d:'eatan',0x7e:'eexp'}
def lower(w):
    if w>>25==0x40:
        op=w&0x3f; ft=(w>>16)&31; fs=(w>>11)&31; fd=(w>>6)&31
        if op>=0x3c:
            sp=((w>>6)&31)<<2 | (w&3)
            return f'{L2.get(sp,"?l%x"%sp)}.{dest(w)} f/i{ft}, f/i{fs}'
        return f'{L1.get(op,"?L%x"%op)} vi{fd}, vi{fs}, vi{ft}'
    op=w>>25; it=(w>>16)&31; is_=(w>>11)&31; imm=w&0x7ff
    if imm&0x400: imm-=0x800
    return f'{L0.get(op,"?o%x"%op)}.{dest(w)} {it}, {is_}, {imm}'
code=open(sys.argv[1],'rb').read()
a=int(sys.argv[2],16); n=int(sys.argv[3])
for i in range(n):
    lo,up=struct.unpack_from('<II',code,a+i*8)
    flags=''.join(c for c,b in zip('IEMDT',(31,30,29,28,27)) if up>>b&1)
    ls=('loadi %g'%struct.unpack('<f',struct.pack('<I',lo))[0]) if up>>31&1 else lower(lo)
    print('%04x %-5s %-34s | %s'%(a+i*8,flags,upper(up),ls))
