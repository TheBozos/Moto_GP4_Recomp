import sys,struct
R=['zero','at','v0','v1','a0','a1','a2','a3','t0','t1','t2','t3','t4','t5','t6','t7','s0','s1','s2','s3','s4','s5','s6','s7','t8','t9','k0','k1','gp','sp','fp','ra']
d=open(sys.argv[1],'rb').read(); base=0x100000-0x1000
start=int(sys.argv[2],16); cnt=int(sys.argv[3])
def s16(x): return x-0x10000 if x&0x8000 else x
I={0x08:'addi',0x09:'addiu',0x0a:'slti',0x0b:'sltiu',0x0c:'andi',0x0d:'ori',0x0e:'xori',0x19:'daddiu'}
M={0x20:'lb',0x21:'lh',0x23:'lw',0x24:'lbu',0x25:'lhu',0x28:'sb',0x29:'sh',0x2b:'sw',0x37:'ld',0x3f:'sd',0x1e:'lq',0x1f:'sq',0x31:'lwc1',0x39:'swc1'}
B={0x04:'beq',0x05:'bne',0x14:'beql',0x15:'bnel',0x06:'blez',0x07:'bgtz'}
SP={0x21:'addu',0x2d:'daddu',0x23:'subu',0x24:'and',0x25:'or',0x2a:'slt',0x2b:'sltu',0x0a:'movz',0x0b:'movn',0x26:'xor',0x27:'nor',0x2f:'dsubu'}
for i in range(cnt):
    a=start+i*4; w=struct.unpack_from('<I',d,a-base)[0]
    op=w>>26; rs=(w>>21)&31; rt=(w>>16)&31; rd=(w>>11)&31; im=w&0xffff; sa=(w>>6)&31; fn=w&63
    t=''
    if w==0: t='nop'
    elif op==0:
        if fn==8: t='jr %s'%R[rs]
        elif fn==9: t='jalr %s'%R[rs]
        elif fn==0xc: t='syscall'
        elif fn in SP: t='%s %s,%s,%s'%(SP[fn],R[rd],R[rs],R[rt])
        elif fn in(0,2,3,0x38,0x3a,0x3c,0x3e,0x3f): t='shift%x %s,%s,%d'%(fn,R[rd],R[rt],sa)
        else: t='special.%x'%fn
    elif op==1: t='regimm%d %s,%08x'%(rt,R[rs],a+4+s16(im)*4)
    elif op in(2,3): t='%s %08x'%('j' if op==2 else 'jal',((a+4)&0xf0000000)|((w&0x3ffffff)<<2))
    elif op in B: t='%s %s,%s,%08x'%(B[op],R[rs],R[rt],a+4+s16(im)*4)
    elif op==0x0f: t='lui %s,0x%x'%(R[rt],im)
    elif op in I: t='%s %s,%s,%d'%(I[op],R[rt],R[rs],s16(im))
    elif op in M: t='%s %s,%d(%s)'%(M[op],R[rt] if op not in(0x31,0x39) else 'f%d'%rt,s16(im),R[rs])
    else: t='op%02x %08x'%(op,w)
    print('%08x: %08x  %s'%(a,w,t))
