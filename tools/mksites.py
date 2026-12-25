# mksites.py CACHE_DIR SITES.TXT: turns sites.txt (from sites.py) into loader/guest/native.<cache id>.sites, what native.c needs to run one macOS build directly.
# record, 8 bytes: address (48 bits), kind (4), offset of the 32-bit displacement (4), length (8)
import re,struct,sys,os,subprocess,collections
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,H); from dsc import Cache; import maths
CD,TXT=sys.argv[1:3]; K=Cache(CD); D=CD+'/dyld_shared_cache_x86_64h'; read=K.rd
S=[]; C=collections.Counter(); bad=[]
def add(a,k,o,l): S.append((a,k,o,l)); C[k]+=1
for l in open(TXT):
    a,b,t=l.rstrip('\n').split('\t'); a=int(a,16); b=bytes.fromhex(b)
    if t.startswith('syscall'):
        x=read(a-5,7)
        if x[2:5]==b'\x49\x89\xca': add(a-3,1,0,5)               # mov r10,rcx; syscall
        elif x[0] in (0xb8,0x0d): add(a-5,2,0,7)                  # mov eax,N (or: or eax,N); syscall
        else: bad.append((hex(a),x.hex()))
        continue
    m=re.search(r'gs:(0x[0-9a-f]+)$|gs:(0x[0-9a-f]+),|gs:\[r\w+\*8\+(0x[0-9a-f]+)\]',t)
    if m and b[0]==0x65:
        d=int(m[1] or m[2] or m[3],16); d-=(d>>63)<<64
        if not -0x30<=d<0x1800: bad.append((hex(a),t)); continue
        for o in range(2,len(b)-4):
            if b[o]&0xc7==4 and b[o+1]&7==5 and struct.unpack_from('<i',b,o+2)[0]==d: add(a,0,o+2,len(b)); break
        else: bad.append((hex(a),t,b.hex()))
    elif len(b)==4 and b[:2] in (b'\x65\x48',b'\x65\x4c') and b[2]==0x8b and b[3]>>6==0 and b[3]&7 not in(4,5):
        n=read(a+4,3)
        if n[0]&0xf0==0x40 and n[1]==0x85 and n[2]>>6==3: add(a,3,0,7)   # mov reg,gs:[reg]; test reg,reg
# padding between functions can put a disassembler out of step, so search for the exact byte patterns as well
import mmap,glob
G=re.compile(rb'\x65([\x40-\x4f]?(?:[\x00-\x0e\x10-\xff]|\x0f.))[\x04\x0c\x14\x1c\x24\x2c\x34\x3c][\x05\x0d\x15\x1d\x25\x2d\x35\x3d\x45\x4d\x55\x5d\x65\x6d\x75\x7d\x85\x8d\x95\x9d\xa5\xad\xb5\xbd\xc5\xcd\xd5\xdd\xe5\xed\xf5\xfd](?:.[\x00-\x17]\x00\x00|[\xd0-\xff]\xff\xff\xff)',re.S)
Y=re.compile(rb'\x49\x89\xca\x0f\x05|[\xb8\x0d]..\x00[\x01-\x03]\x0f\x05',re.S); Z=re.compile(rb'\x65[\x48\x4c]\x8b[\x00-\x3f][\x48\x4d]\x85[\xc0-\xff]',re.S)
have={x[0] for x in S}; new=[]
for p in sorted(glob.glob(D+'*')):
    if p.endswith(('.map','.symbols','.atlas','.a2s')): continue
    f=open(p,'rb'); M=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ); va,n,fo=struct.unpack_from('<QQQ',M,struct.unpack_from('<I',M,0x138)[0]); assert fo==0
    for x in G.finditer(M,0,n):
        g=x.group(); op=g[2] if g[1]>>4==4 else g[1]
        if op not in(0x8b,0x89,0x3b,0x39,0x33,0x83,0x81,0xc7,0xc6,0x80,0x0f,0x23,0x21,0x03,0xff) or not(g[-5]==0x25 or (g[-5]&0xc7==0xc5 and op in(0x8b,0x89) and g[-4:]==b'\0'*4)): continue # the rest are tails of other instructions
        if va+x.start() not in have: add(va+x.start(),0,x.end()-x.start()-4,x.end()-x.start()); new.append(('gs',hex(va+x.start()),x.group().hex(' ')))
    for x in Y.finditer(M,0,n):
        k=1 if x.group()[0]==0x49 else 2
        if va+x.start() not in have: add(va+x.start(),k,0,5 if k==1 else 7); new.append(('call',hex(va+x.start()),x.group().hex(' ')))
    for x in Z.finditer(M,0,n):
        g=x.group()
        if g[3]&7 not in(4,5) and (g[3]>>3&7)==(g[6]>>3&7)==(g[6]&7) and 0x7ff802000000<=va+x.start()<0x7ff803000000 and va+x.start() not in have: add(va+x.start(),3,0,7); new.append(('reg',hex(va+x.start()),g.hex(' ')))
print('found by pattern only',len(new)); [print(*x) for x in new if x[0]=='reg' or (x[0]=='gs' and ' 8b ' not in x[2])]; print(collections.Counter((x[0],x[2][:8],x[2][-11:]) for x in new if x[0]=='gs').most_common(12))
# the thread library also reaches the same data through the thread's own pointer
LO,HI=0xb0,0x18e0; base=next(a for k,a in K.img.items() if k.endswith('/libsystem_pthread.dylib')); n=next(vs for g,va,vs,_ in K.segs(base) if g=='__TEXT')
import tempfile; d=tempfile.mkdtemp(); by=read(base,n)
nc=struct.unpack_from('<I',by,16)[0]; o=32
for _ in range(nc):
    cmd,cs=struct.unpack_from('<II',by,o)
    if cmd==0x26: fso,fsz=struct.unpack_from('<II',by,o+8)
    if cmd==0x19 and by[o+8:o+18]==b'__LINKEDIT': lva,_,lfo=struct.unpack_from('<QQQ',by,o+24)
    o+=cs
fs=read(lva+fso-lfo,fsz); F=[]; at=0; i=0
while i<len(fs):
    v=0; sh=0
    while True:
        c=fs[i]; i+=1; v|=(c&127)<<sh; sh+=7
        if not c&128: break
    if not v: break
    at+=v; F.append(at)
print(len(F),'thread library functions'); src='.text\n'
for q,r in zip(F,F[1:]+[n]): src+='f%x: .p2align 6,0x90\n'%q+'\n'.join('.byte '+','.join(map(str,by[k:min(k+16,r)])) for k in range(q,r,16))+'\n.fill 64,1,0x90\n'
P=[]
for w in range(1):
    pos=0; P=[]; blob=b''; mp=[]
    for q,r in zip(F,F[1:]+[n]): mp.append((len(blob),q,r-q)); blob+=by[q:r]+b'\x90'*32
    open(d+'/x.s','w').write('.text\n'+'\n'.join('.byte '+','.join(map(str,blob[i:i+16])) for i in range(0,len(blob),16)))
    subprocess.run(['clang','-arch','x86_64','-c',d+'/x.s','-o',d+'/x.o'],check=True)
    k=0
    for l in subprocess.run(['otool','-tV',d+'/x.o'],capture_output=True,text=True).stdout.splitlines()[2:]:
        p=l.split('\t',1)
        if len(p)<2: continue
        q=int(p[0],16)
        while k+1<len(mp) and mp[k+1][0]<=q: k+=1
        P.append((q-mp[k][0]+mp[k][1],p[1].replace('\t',' ')))
for (o,t),(o2,_) in zip(P,P[1:]):
    m=re.search(r'(-?0x[0-9a-f]+)\((%r\w+)[,)]',t)
    if not m or t.startswith('lea') or m[2] in('%rsp','%rbp','%rip') or 'gs:' in t: continue
    v=int(m[1],16)
    if not LO<=v<HI: continue
    if not 0<o2-o<16: o2=o+15
    b=by[o:o2]
    for q in range(1,len(b)-3):
        mr=b[q-1] if True else 0
        # displacement right after modrm (mod=2) or after modrm+sib
        if struct.unpack_from('<i',b,q)[0]==v and ((b[q-1]>>6==2 and b[q-1]&7!=4) or (q>1 and b[q-2]>>6==2 and b[q-2]&7==4)): add(base+o,4,q,len(b)); break
    else: bad.append((hex(base+o),t,b.hex()))
S.sort(); print(dict(C),'skipped',len(bad)); [print(*x) for x in bad[:30]]
main=len(S)
for a in maths.sidt(K): S.append((a,5,0,20))                               # the processor's number, see patch() in native.c
S.sort()
for p,c in maths.runs(maths.pages(K)): S.append((maths.B+(p<<16),6,0,c))     # data of the maths libraries: 64 KB pages, count; see mem_maths() in mem.c
f=H+'/../loader/guest/native.%s.sites'%K.uuid.hex(); open(f,'wb').write(b'TTSN0002'+K.uuid+b''.join(struct.pack('<Q',a|k<<48|o<<52|l<<56) for a,k,o,l in S)); print(f,main,len(S))
