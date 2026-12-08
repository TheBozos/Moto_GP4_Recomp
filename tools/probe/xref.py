import sys,struct
path=sys.argv[1]; targets=[int(x,16) for x in sys.argv[2:]]
d=open(path,'rb').read(); base=0x100000; off=0x1000
tsz=0x23ec98
code=d[off:off+tsz]
n=len(code)//4
w=struct.unpack('<%dI'%n,code)
# track lui per reg in a window
for i in range(n):
    ins=w[i]
    if ins>>26==0x0f:
        rt=(ins>>16)&31; hi=ins&0xffff
        for j in range(i+1,min(i+12,n)):
            x=w[j]; op=x>>26
            if op in(0x09,0x23,0x2b,0x20,0x24,0x21,0x25,0x28,0x29,0x31,0x35,0x37,0x39,0x3d,0x3f,0x1e,0x1f) and ((x>>21)&31)==rt:
                lo=x&0xffff; lo=lo-0x10000 if lo&0x8000 else lo
                a=(hi<<16)+lo
                if a in targets: print('%08x -> %08x'%(base+j*4,a))
