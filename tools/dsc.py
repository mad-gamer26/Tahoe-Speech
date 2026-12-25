# dsc.py: small reader for a shared cache folder: images, their segments and sections
import struct,mmap,glob
class Cache:
    def __init__(s,d):
        s.M=[]
        for p in sorted(glob.glob(d+'/dyld_shared_cache_x86_64h*')):
            if p.endswith(('.map','.symbols','.atlas','.a2s')): continue
            f=open(p,'rb'); m=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ); mo,mc=struct.unpack_from('<II',m,0x138)
            for i in range(mc): a,n,fo=struct.unpack_from('<QQQ',m,mo+i*56); s.M.append((a,n,fo,m))
            if p.endswith('h'): s.main=m
        s.uuid=s.main[0x58:0x68]; io,ic=struct.unpack_from('<II',s.main,0x1c0); s.img={}
        for i in range(ic):
            a,_,_,po,_=struct.unpack_from('<QQQII',s.main,io+i*32); s.img[s.main[po:s.main.find(b'\0',po)].decode()]=a
    def rd(s,a,n):
        for b,z,fo,m in s.M:
            if b<=a<b+z: return m[fo+a-b:fo+a-b+n]
    def segs(s,a):
        h=s.rd(a,32); nc,sc=struct.unpack_from('<II',h,16); c=s.rd(a+32,sc); o=0; r=[]
        for _ in range(nc):
            cmd,cs=struct.unpack_from('<II',c,o)
            if cmd==0x19:
                va,vs=struct.unpack_from('<QQ',c,o+24); ns=struct.unpack_from('<I',c,o+64)[0]; S=[]
                for k in range(ns):
                    q=o+72+k*80; ad,sz=struct.unpack_from('<QQ',c,q+32); S.append((c[q:q+16].rstrip(b'\0').decode(),ad,sz,struct.unpack_from('<I',c,q+64)[0]))
                r.append((c[o+8:o+24].rstrip(b'\0').decode(),va,vs,S))
            o+=cs
        return r
