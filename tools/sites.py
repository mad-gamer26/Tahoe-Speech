# sites.py CACHE_DIR OUT (on Linux, with objdump): lists every instruction in the shared cache that touches the thread register or calls the kernel
import struct,mmap,glob,sys,os,subprocess,tempfile,collections
from concurrent.futures import ThreadPoolExecutor
D=sys.argv[1]; M=[]
for p in sorted(glob.glob(D+'/dyld_shared_cache_x86_64h*')):
    if p.endswith(('.map','.symbols','.atlas','.a2s')): continue
    f=open(p,'rb'); m=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ); mo,mc=struct.unpack_from('<II',m,0x138)
    for i in range(mc):
        a,n,fo,so,ss,fl,mp,ip=struct.unpack_from('<5QQII',m,mo+i*56); M.append((a,n,fo,m,mp))
    if p.endswith('h'): main=m
def rd(a,n):
    for s,z,fo,m,mp in M:
        if s<=a<s+z: return m[fo+a-s:fo+a-s+n]
io,ic=struct.unpack_from('<II',main,0x1c0); R=[]
for i in range(ic):
    a=struct.unpack_from('<Q',main,io+i*32)[0]; h=rd(a,32); nc,sc=struct.unpack_from('<II',h,16); c=rd(a+32,sc); o=0
    for _ in range(nc):
        cmd,cs=struct.unpack_from('<II',c,o)
        if cmd==0x19:
            ns=struct.unpack_from('<I',c,o+64)[0]
            for k in range(ns):
                q=o+72+k*80; ad,sz=struct.unpack_from('<QQ',c,q+32); fl=struct.unpack_from('<I',c,q+64)[0]
                if fl&0x80000400 and sz: R.append((ad,sz))
        o+=cs
R.sort(); print(ic,'images',len(R),'code areas',sum(z for _,z in R)>>20,'MB',file=sys.stderr)
J=[]; cur=[];n=0
for a,z in R:
    cur.append((a,z)); n+=z
    if n>6<<20: J.append(cur); cur=[]; n=0
if cur: J.append(cur)
def run(j):
    out=[]; base=j[0][0]
    d=tempfile.NamedTemporaryFile(dir='/dev/shm',delete=False)
    # areas are padded with breakpoints so that each one starts in step
    pos=0; mp=[]
    for a,z in j: b=rd(a,z); d.write(b); mp.append((pos,a,z)); pos+=z; pad=32+(-pos&15); d.write(b'\xcc'*pad); pos+=pad
    d.close(); p=subprocess.Popen("nice objdump -D -w -z -b binary -m i386:x86-64 -M intel %s | grep -E 'gs:|gs[ab ]|syscall|sysenter|int +0x|fs:|rdfs'"%d.name,shell=True,stdout=subprocess.PIPE,text=True)
    k=0
    for l in p.stdout:
        t=l.rstrip('\n').split('\t')
        if len(t)<3: continue
        o=int(t[0].strip()[:-1],16)
        while k+1<len(mp) and mp[k+1][0]<=o: k+=1
        q,a,z=mp[k]
        if o-q<z: out.append('%x\t%s\t%s'%(a+o-q,t[1].strip(),t[2].strip()))
    os.unlink(d.name); return out
with ThreadPoolExecutor(8) as x, open(sys.argv[2],'w') as f:
    for o in x.map(run,J): f.write('\n'.join(o)+('\n' if o else ''))
