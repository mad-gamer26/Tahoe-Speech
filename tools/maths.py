# maths.py : what mksites.py needs to know about the maths libraries and the processor number
from dsc import Cache
import re
LIBS=re.compile(r'/(Accelerate\.framework/.*|libswiftAccelerate\.dylib|CoreML|Espresso|MIL|MLAssetIO|SiriTTS|SiriTTSService|SiriTTSTraining|ANEServices|libsystem_m\.dylib)$')
B=0x7ff800000000
def pages(c,rx=LIBS):
    P=set()
    for n,a in c.img.items():
        if rx.search(n):
            for g,va,vs,_ in c.segs(a):
                if g.startswith('__DATA') or g=='__AUTH_CONST' or g=='__OBJC_CONST':
                    if vs: P|=set(range((va-B)>>16,((va+vs-1-B)>>16)+1))
    return P
def runs(P):
    r=[]
    for p in sorted(P):
        if r and r[-1][0]+r[-1][1]==p and r[-1][1]<255: r[-1][1]+=1
        else: r.append([p,1])
    return r
def sidt(c):
    o=[]
    for n in ('libsystem_malloc.dylib','libdispatch.dylib','libsystem_pthread.dylib','libsystem_kernel.dylib','libsystem_platform.dylib','libsystem_c.dylib','libobjc.A.dylib'):
        a=next(a for k,a in c.img.items() if k.endswith('/'+n))
        for g,va,vs,S in c.segs(a):
            for x in S:
                if x[0]!='__text': continue
                d=c.rd(x[1],x[2])
                for m in re.finditer(rb'\x0f\x01(?=[\x48-\x4f\x0c\x0d\x88-\x8f])',d):
                    b=d[m.start():m.start()+20]
                    if any((b[k:k+4]==b'\xff\x0f\0\0') or b[k:k+3]==b'\x83\xe2\x3f' for k in range(4,16)): o.append(x[1]+m.start())
    return sorted(o)
