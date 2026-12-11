import sys,os,struct
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import iso
out=open(sys.argv[1],'w')
for p,(sz,lba) in sorted(iso.files.items()):
    if not p.endswith(('.IMF','.ISF','.MSV')): continue
    h=iso.read(p,0,0x40)
    if h[:4]!=b'MSVp':
        out.write(f'{p}\t{sz}\tNOHDR\t{h[:16].hex()}\n'); continue
    ver,res,dsz,rate=struct.unpack('>IIII',h[4:20])
    name=h[0x20:0x40].split(b'\0')[0].decode('latin-1')
    # count channels: headers at k*0x20000
    ch=1
    if sz>0x20000:
        for k in range(1,16):
            if k*0x20000>=sz: break
            if iso.read(p,k*0x20000,4)==b'MSVp': ch+=1
            else: break
    dur=dsz/16*28/rate
    out.write(f'{p}\t{sz}\t{ver}\t{res}\t{dsz}\t{rate}\t{ch}\t{dur:.1f}\t{sz/(ch*dsz) if dsz else 0:.3f}\t{name}\t{h[0x14:0x20].hex()}\n')
