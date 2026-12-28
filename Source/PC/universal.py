"""Combine a pair of unmodified Mach-O files; pass amd64 arm64 output."""
import pathlib,struct,sys
def inspect(b,cpu):
    h=struct.unpack_from('<8I',b)
    assert h[0]==0xfeedfacf and h[1]==cpu and h[3]==2
    offset=32
    for n in range(h[4]):
        cmd,size=struct.unpack_from('<II',b,offset)
        if cmd in (0x32,0x24):
            v=struct.unpack_from('<I',b,offset+(12 if cmd==0x32 else 8))[0]
            print('minimum',v>>16,(v>>8)&255)
        if cmd==0x1d:
            a,z=struct.unpack_from('<II',b,offset+8)
            assert a+z<=len(b) and b[a:a+4]==bytes.fromhex('fade0cc0')
            print('Code signature section',z)
        offset+=size
    assert offset==32+h[5]
    return h[1],h[2]
def combine(x,y,out):
    b=bytearray(48)
    struct.pack_into('>II',b,0,0xcafebabe,2)
    for i,f in enumerate([x,y]):
        data=pathlib.Path(f).read_bytes()
        cpu,sub=inspect(data,[0x1000007,0x100000c][i])
        b.extend(bytes(-len(b)%16384))
        struct.pack_into('>5I',b,8+i*20,cpu,sub,len(b),len(data),14)
        b.extend(data)
    out=pathlib.Path(out)
    out.write_bytes(b);out.chmod(0o755)
    for i,f in enumerate([x,y]):
        _,_,k,n,_=struct.unpack_from('>5I',out.read_bytes(),8+i*20)
        assert out.read_bytes()[k:k+n]==pathlib.Path(f).read_bytes()
if __name__=='__main__':combine(*sys.argv[1:])
