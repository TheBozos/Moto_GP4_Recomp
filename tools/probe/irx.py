import sys,struct,re
for p in sys.argv[1:]:
    d=open(p,'rb').read()
    name=p.split('/')[-1]
    # import tables: magic 0x41e00000, then 0, version, name[8]
    imps=[]
    for m in re.finditer(rb'\x00\x00\xe0\x41',d):
        o=m.start()
        if o%4: continue
        ver=struct.unpack_from('<I',d,o+8)[0]; nm=d[o+12:o+20].split(b'\0')[0].decode('latin1')
        # count stubs: pairs (jr ra ; addiu zero,zero,N)
        k=o+20; ords=[]
        while k+8<=len(d):
            a,b=struct.unpack_from('<II',d,k)
            if a==0x03e00008 and (b&0xffff0000)==0x24000000: ords.append(b&0xffff); k+=8
            else: break
        imps.append('%s%s'%(nm,ords))
    # export table: magic 0x41c00000
    ex=[d[m.start()+12:m.start()+20].split(b'\0')[0].decode('latin1') for m in re.finditer(rb'\x00\x00\xc0\x41',d) if m.start()%4==0]
    # direct hw: lui 0xbf90 (SPU2) / 0xbf80 (iop hw/dma)
    code=d
    hw=set()
    for i in range(0,len(d)-3,4):
        w=struct.unpack_from('<I',d,i)[0]
        if w>>26==0x0f and (w&0xffff) in (0xbf90,0xbf80,0xbf40,0xbf00,0xbe00): hw.add(hex(w&0xffff))
    mod=re.search(rb'([A-Za-z0-9_]{3,})\x00',d[d.find(b'\x00'*0)-0:0]) 
    print('%-12s exports=%s hw_lui=%s\n   imports=%s'%(name,ex,sorted(hw),' '.join(imps)))
