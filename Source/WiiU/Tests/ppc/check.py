import struct, numpy as np,subprocess,hashlib
rng=np.random.default_rng(17761)
def run(f,bpp,a,e,lit=1,w=854,h=480,pitch=896):
    assert a.shape[:2]==(h,w) and a.nbytes==w*h*bpp and e.shape==(h,w,4)
    pad=np.full((h,pitch,bpp),0xfd,dtype='u1')
    pad[:,:w,:]=np.frombuffer(a.tobytes(),dtype='u1').reshape(h,w,bpp)
    raw=subprocess.check_output(['qemu-ppc','-cpu','750','./oracle.elf'],input=struct.pack('>IIII',f,w,h,pitch)+pad.tobytes())
    status=struct.unpack('>III',raw[:12])
    assert status==(0x12345678,bpp,lit),(hex(f),status)
    got=np.frombuffer(raw[12:],dtype='u1').reshape(270,480,4)
    expected=e[np.arange(270)[:,None]*h//270,np.arange(480)[None,:]*w//480]
    if not np.array_equal(got,expected):
        y,x,c=np.argwhere(got!=expected)[0]
        raise Exception((hex(f),y,x,c,got[y,x],expected[y,x],a[y*h//270,x*w//480]))
    print('PASS %03x %sx%s pitch %s lit=%s %s'%(f,w,h,pitch,lit,hashlib.sha256(raw[12:]).hexdigest()[:12]),flush=True)
w,h=854,480
def gen(m):return rng.integers(0,m,size=(h,w),dtype='u4')
def rgba(r,g,b,a=None):
    if a is None:a=np.full((h,w),255)
    return np.stack([r,g,b,a],axis=2).astype('u1')
r,g,b,a=(gen(1024) for _ in range(4))
r[0,:5]=[1023,0,0,1,327]; g[0,:5]=[0,0,1023,765,1]; b[0,:5]=[0,1023,0,332,524]
for f in (0x19,0x119,0x419):
    src=(r+1024*g+1024**2*b+1024**3*(a%4)).astype('<u4')
    run(f,4,src,rgba(r//4,g//4,b//4))
for f in (0x1a,0x11a,0x41a):
    v=rgba(r%256,g%256,b%256,a%256);run(f,4,v,v)
for f in (0x1b,0x11b):
    src=((a%4)+4*b+4096*g+4194304*r).astype('<u4')
    run(f,4,src,rgba(r//4,g//4,b//4))
def expand(x,d):
    v=x%(1<<d)
    return v*(1<<(8-d))+v//(1<<(2*d-8))
for f,rn,gn,bn,an in ((8,5,6,5,0),(10,5,5,5,1),(11,4,4,4,4),(12,5,5,5,1)):
    src=(r%(1<<rn))+((g%(1<<gn))<<rn)+((b%(1<<bn))<<(rn+gn))+((a%(1<<an))<<(rn+gn+bn))
    if f==12:src=((r%32)<<11)+((g%32)<<6)+((b%32)<<1)+(a%2)
    run(f,2,src.astype('<u2'),rgba(expand(r,rn),expand(g,gn),expand(b,bn)))
src=rng.integers(0,65536,size=(h,w,4),dtype='<u2')
run(0x1f,8,src,rgba(*(src[:,:,c]//256 for c in range(3))))
def norm(x):
    fp=np.nan_to_num(x.astype('f8'),nan=0.,neginf=0.,posinf=1.)
    return np.floor(np.clip(fp,0,1)*255+0.5)
run(0x820,8,src,rgba(*(norm(src[:,:,c].copy().view('<f2')) for c in range(3))))
r,g,b=gen(2048),gen(2048),gen(1024)
def unsignedFP(x,n):
    return norm((x*(1<<(10-n))).astype('<u2').view('<f2'))
run(0x816,4,(r+(g<<11)+(b<<22)).astype('<u4'),rgba(unsignedFP(r,6),unsignedFP(g,6),unsignedFP(b,5)))
for w,h,p in [(1,1,32),(1280,720,1344),(853,479,867),(480,270,480)]:
    src=rng.integers(0,256,size=(h,w,4),dtype='u1')
    run(0x1a,4,src,src,1,w,h,p)
for n in (0,3,4):
    src=np.zeros((270,480,4),dtype='u1');src[:,:,3]=255;src[0,:n,0]=100
    run(0x1a,4,src,src,int(n>=4),480,270,512)
run(0xdead,0,np.empty((1,1,0),dtype='u1'),np.zeros((1,1,4),dtype='u1'),0,1,1,1)
