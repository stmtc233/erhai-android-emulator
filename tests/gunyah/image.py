#!/usr/bin/env python3
"""image.py SYSTEM_IMAGE_DIR [PARTITION:/PATH=REGEX|* ...]: reads vendor.img and system.img without mounting or changing them.
Lists every file, or prints a file (*) or those of its strings that match. GPT, dynamic partitions, EROFS with LZ4 clusters; no more."""
import re
import mmap, struct, sys
def gpt(m):
    n=struct.unpack_from('<I',m,592)[0];r={}
    for i in range(n):
        e=m[1024+128*i:1024+128*i+128]
        if e[:16]!=bytes(16):
            a,b=struct.unpack_from('<QQ',e,32);r[e[56:].decode('utf-16le').strip('\0')]=(a*512,(b-a+1)*512)
    return r
def lp(m,base):
    g=base+4096;assert m[g:g+4]==b'gDla'
    for slot in (base+4096*3,):
        h=slot;assert m[h:h+4]==b'0PLA',m[h:h+4]
        hs=struct.unpack_from('<I',m,h+8)[0]
        d=[struct.unpack_from('<III',m,h+80+12*i) for i in range(4)]
        t=h+hs;parts=[];ext=[]
        for i in range(d[1][1]):
            s=struct.unpack_from('<QIQI',m,t+d[1][0]+i*d[1][2]);ext.append(s)
        for i in range(d[0][1]):
            o=t+d[0][0]+i*d[0][2];name=m[o:o+36].rstrip(b'\0').decode();a,f,n,gr=struct.unpack_from('<IIII',m,o+36)
            parts.append((name,[(base+e[2]*512,e[0]*512,e[1]) for e in ext[f:f+n]]))
    return parts
class Erofs:
    def __init__(s,m,segs):
        s.m=m;s.segs=segs;b=s.read(1024,128);assert b[:4]==b'\xe2\xe1\xf5\xe0'
        s.bb=b[12];s.root=struct.unpack_from('<H',b,14)[0];s.meta=struct.unpack_from('<I',b,40)[0];s.xattr=b;s.feat=struct.unpack_from('<I',b,80)[0]
        s.bs=1<<s.bb
    def read(s,o,n):
        out=b''
        for a,l,_ in s.segs:
            if o<l:
                k=min(n,l-o);out+=s.m[a+o:a+o+k];n-=k;o+=k
                if not n:break
            o-=l
        return out
    def inode(s,nid):
        o=(s.meta<<s.bb)+nid*32;f=struct.unpack('<H',s.read(o,2))[0];ext=f&1;lay=(f>>1)&7
        b=s.read(o,64);xc=struct.unpack_from('<H',b,2)[0];mode=struct.unpack_from('<H',b,4)[0]
        if ext: size=struct.unpack_from('<Q',b,8)[0];raw=struct.unpack_from('<I',b,16)[0];h=64
        else: size=struct.unpack_from('<I',b,8)[0];raw=struct.unpack_from('<I',b,16)[0];h=32
        x=12+4*(xc-1) if xc else 0
        return mode,size,lay,raw,o+h+x
    def data(s,nid):
        mode,size,lay,raw,inl=s.inode(nid)
        if lay==0:return s.read(raw<<s.bb,size)
        if lay==2:
            full=(size-1)//s.bs*s.bs if size else 0
            return s.read(raw<<s.bb,full)+s.read(inl,size-full)
        return None
    def walk(s,nid=None,path=''):
        nid=s.root if nid is None else nid
        d=s.data(nid)
        if d is None: print('compressed dir?',path);return
        for b in range(0,len(d),s.bs):
            k=d[b:b+s.bs]
            n=struct.unpack_from('<H',k,8)[0]//12;e=[struct.unpack_from('<QHBB',k,12*i) for i in range(n)]
            for i,(ni,no,ft,_) in enumerate(e):
                end=e[i+1][1] if i+1<n else len(k);name=k[no:end].split(b'\0')[0].decode()
                if name in('.','..'):continue
                p=path+'/'+name;mode,size,lay,raw,inl=s.inode(ni)
                link=''
                if ft==7: link=' -> '+((s.data(ni) or b'?').decode())
                yield p,ft,size,link,ni
                if ft==2: yield from s.walk(ni,p)
def images(R):
    f=open(R+'/vendor.img','rb');m=mmap.mmap(f.fileno(),0,prot=mmap.PROT_READ);a,n=gpt(m)['vendor'];yield 'vendor',Erofs(m,[(a,n,0)])
    f=open(R+'/system.img','rb');m=mmap.mmap(f.fileno(),0,prot=mmap.PROT_READ);a,n=gpt(m)['super']
    for name,seg in lp(m,a):
        if not seg: continue
        try: yield name,Erofs(m,seg)
        except AssertionError: print('##',name,'not EROFS',seg)
def lz4(src,n):
    out=bytearray();i=0;L=len(src)
    while i<L:
        t=src[i];i+=1;l=t>>4
        if l==15:
            while True:
                b=src[i];i+=1;l+=b
                if b!=255:break
        out+=src[i:i+l];i+=l
        if len(out)>=n or i>=L:break
        o=src[i]|src[i+1]<<8;i+=2;l=t&15
        if l==15:
            while True:
                b=src[i];i+=1;l+=b
                if b!=255:break
        l+=4;p=len(out)-o;assert o and p>=0
        if o>=l: out+=out[p:p+l]
        else: out+=(out[p:]*(l//o+1))[:l]
    return bytes(out[:n])
def content(e,nid):
    d=e.data(nid)
    if d is not None:return d
    mode,size,lay,raw,inl=e.inode(nid);assert lay==3,lay
    h=(inl+7)&~7;adv,alg,cb=struct.unpack('<HBB',e.read(h+4,4));assert alg&15==0,alg
    lb=12+(cb&7);assert lb==12;big=adv&6;base=h+8;tot=(size+4095)>>12
    i4=((32-base%32)//4)&7;n2=(tot-i4)//16*16 if adv&1 and i4<tot else 0
    idx=e.read(base-base%32,tot*4+96);off=base%32
    def one(lcn):
        pos=off;l=lcn
        if l>=i4:
            pos+=i4*4;l-=i4
            if l<n2: sh=1
            else: pos+=n2*2;l-=n2;sh=2
        else: sh=2
        pos+=l<<sh;v=16 if sh==1 else 2;sz=v<<sh;bits=(sz-4)*8//v
        # packs are aligned in the image
        a=pos-(pos%sz);i=(pos-a)>>sh;k=idx[a:a+sz];num=int.from_bytes(k,'little')
        g=lambda j:((num>>(j*bits))&0xfff,(num>>(j*bits+12))&3)
        lo,ty=g(i)
        if ty==2:return ty,lo,None
        nb=0 if big else 1;j=i
        while j>0:
            j-=1;q,t=g(j)
            if t==2:
                if big:
                    if q&0x800: j-=1;nb+=q&0x7ff;continue
                    j-=q-2;continue
                j-=q
                if j>=0:nb+=1
                continue
            nb+=1
        return ty,lo,struct.unpack_from('<I',k,sz-4)[0]+nb
    es=[one(i) for i in range(tot)];heads=[i for i in range(tot) if es[i][0]!=2];out=bytearray()
    for n,i in enumerate(heads):
        ty,o,pb=es[i];start=(i<<12)+o
        end=(heads[n+1]<<12)+es[heads[n+1]][1] if n+1<len(heads) else size
        c=es[i+1][1]&0x7ff if i+1<tot and es[i+1][0]==2 and es[i+1][1]&0x800 else 1
        b=e.read(pb<<12,c<<12);ln=end-start;assert start==len(out),(start,len(out))
        if ty==0:
            if adv&16: b=b[o:]+b[:o]
            out+=b[:ln]
        else: out+=lz4(b.lstrip(b'\0'),ln)
    assert len(out)==size,(len(out),size);return bytes(out)

if __name__ == '__main__':
    asked = dict(w.split('=', 1) for w in sys.argv[2:])
    for name, e in images(sys.argv[1]):
        for path, kind, size, link, nid in e.walk():
            full = name + ':' + path
            if not asked: print(f'{full}\t{"d" if kind == 2 else size}{link}')
            elif full in asked:
                d = content(e, nid)
                print('=====', full, len(d))
                if asked[full] == '*': print(d.decode('utf-8', 'replace'))
                else:
                    want = re.compile(asked[full].encode(), re.I)
                    print('\n'.join(sorted({s.decode()[:150] for s in re.findall(rb'[\x20-\x7e]{5,}', d) if want.search(s)})))
