"""Character model data in a PS2_DUMP memory image (docs/MODELS.md): bones_of(), pieces(), verts(), roles(), model_verts().
Used as a library: from rd_models import *  (needs tools/ram.py-style helpers load/w/f, defined below)."""
import struct, sys, numpy as np
def load(path): return open(path, 'rb').read()[:32 << 20]
def w(b, a): return struct.unpack_from('<I', b, a)[0]
def f(b, a): return struct.unpack_from('<f', b, a)[0]
def bones_of(B, model):
    out=[]; b=w(B,model+4)
    while 0x100000<=b<0x2000000 and len(out)<96: out.append(b); b=w(B,b+4)
    return out
def pieces(B, start, span=0x200000):
    """mesh pieces in a model file: header (0x58,0,4,counts, 8 block numbers) then the DMA ret tag and UNPACK 0x6C028000"""
    arr=np.frombuffer(B[start:start+span],dtype='<u4')
    out=[]
    idx=np.where((arr[:-12]==0x58)&(arr[1:-11]==0)&(arr[2:-10]==4))[0]
    for i in idx:
        tag=int(arr[i+12]); 
        if (tag>>28)!=6 or arr[i+12+7]!=0x6c028000: continue
        blocks=[int(x) for x in arr[i+4:i+12] if x!=0xffffffff]
        out.append((start+(i+12)*4, blocks))
    return out
def verts(B, ref):
    """(address of v0, int16 xyz, scale, weights[8]) per vertex"""
    qwc=w(B,ref)&0xffff; p=ref+8; end=ref+16+qwc*16; out=[]; nloop=0
    while p<end:
        code=w(B,p); cmd=(code>>24)&0x7f; num=((code>>16)&0xff) or 256; p+=4
        if cmd>=0x60:
            vn=(cmd>>2)&3; vl=cmd&3; size=[4,2,1,2][vl]*(vn+1); nb=((num*size+3)//4)*4
            if cmd==0x6c: nloop=w(B,p)&0x7fff
            if cmd==0x6d and nloop:
                per=num//nloop
                v=np.frombuffer(B[p:p+nloop*per*8],dtype='<i2').reshape(nloop,per*4)
                for k,r in enumerate(v):
                    wt=np.concatenate([r[12:16],r[16:20]])/4096.0 if per>=5 else np.array([1.0]+[0]*7)
                    out.append((p+k*per*8, r[0:3].astype(float), r[7]/32768.0, wt, per))
            p+=nb
        elif cmd==0x30 or cmd==0x31: p+=16
        elif cmd==0x20: p+=4
    return out
def roles(B, model):
    bl=bones_of(B,model); n=len(bl)
    par=[-1]*n; kids=[0]*n
    for i,b in enumerate(bl):
        p=w(B,b)
        for j,bb in enumerate(bl):
            if bb==p: par[i]=j; kids[j]+=1
    y=[f(B,b+0x44) for b in bl]
    hips=next((i for i in range(n) if kids[i]>=3),-1)
    spine=[]; at=hips
    while True:
        ch=[j for j in range(n) if par[j]==at and y[j]<y[at]-0.02]
        if not ch: break
        at=min(ch,key=lambda j:y[j]); spine.append(at)
    chest=next((k for k in spine if kids[k]>=3),-1)
    head=spine[spine.index(chest)+1] if chest in spine and spine.index(chest)+1<len(spine) else -1
    return bl,par,hips,chest,head
def model_verts(B, ch, files):
    model=w(B,ch+0xF0); file=w(B,ch+0x110)
    nxt=[x for x in files if x>file]; span=(nxt[0]-file) if nxt else 0x100000
    bl=bones_of(B,model)
    own={}
    for i,b in enumerate(bl):
        blk=w(B,b+0xe4)
        if blk: own[w(B,blk+0xc)]=i
    out=[]
    for r,blocks in pieces(B,file,span):
        bi=[own.get(x,-1) for x in blocks]
        for a,pos,s,wt,per in verts(B,r):
            wb={}
            for k,x in enumerate(wt):
                if x>0 and k<len(bi): wb[bi[k]]=wb.get(bi[k],0)+x
            if per<5: wb={bi[0]:1.0}
            out.append((a,pos*s,wb,s))
    return out
