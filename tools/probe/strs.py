import sys,re
data=open(sys.argv[1],'rb').read()
base=int(sys.argv[2],16) if len(sys.argv)>2 else 0  # vaddr - fileoff
for m in re.finditer(rb'[\x20-\x7e]{5,}',data):
    print('%08x %s'%(m.start()+base, m.group().decode()))
