# MSVp (IMF/ISF/MSV) reader + PS-ADPCM decoder. usage: msv.py <isopath> <outdir> [seconds]
import sys,os,struct,wave
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import iso
import array,math
COEF=[(0,0),(60,0),(115,-52),(98,-55),(122,-60)]
BLK=0x20000
def channels(p):
    d=iso.read(p); sz=len(d)
    ver,res,dsz,rate=struct.unpack('>IIII',d[4:20])
    nch=1
    while nch*BLK<sz and d[nch*BLK:nch*BLK+4]==b'MSVp': nch+=1
    if sz<=BLK: nch=1
    chans=[]
    for k in range(nch):
        buf=bytearray(); i=k
        while i*BLK<sz and len(buf)<dsz+0x40:
            buf+=d[i*BLK:(i+1)*BLK]; i+=nch
        chans.append(bytes(buf[0x40:0x40+dsz]))
    names=[d[k*BLK+0x20:k*BLK+0x30].split(b'\0')[0].decode() for k in range(nch)]
    return rate,chans,names
def decode(b,maxframes=None):
    n=len(b)//16
    if maxframes: n=min(n,maxframes)
    out=array.array('h',bytes(n*56)); h1=h2=0; ends=0
    for f in range(n):
        fr=b[f*16:f*16+16]; sh=fr[0]&15; flt=fr[0]>>4; flag=fr[1]
        if flag&1: ends+=1
        c1,c2=COEF[flt] if flt<5 else (0,0)
        for j in range(28):
            nib=(fr[2+j//2]>>((j&1)*4))&15
            if nib>=8: nib-=16
            s=(nib<<12)>>sh
            s+= (h1*c1+h2*c2)>>6   # approx (int)
            s=max(-32768,min(32767,s)); out[f*28+j]=s; h2=h1; h1=s
    return out,ends
if __name__=='__main__':
    p=sys.argv[1]; od=sys.argv[2]; secs=float(sys.argv[3]) if len(sys.argv)>3 else 20
    rate,chans,names=channels(p); print(p,rate,len(chans),names)
    mf=int(secs*rate/28)
    pcm=[decode(c,mf)[0] for c in chans]
    def rms(a): return math.sqrt(sum(x*x for x in a)/max(1,len(a)))
    def corr(a,b):
        ma=sum(a)/len(a); mb=sum(b)/len(b)
        num=sum((x-ma)*(y-mb) for x,y in zip(a,b)); return num/math.sqrt(sum((x-ma)**2 for x in a)*sum((y-mb)**2 for y in b)+1e-9)
    for i,a in enumerate(pcm): print(i,names[i],'rms',int(rms(a)),'peak',max(abs(x) for x in a))
    for i in range(0,len(pcm)-1,2): print('corr',i,i+1,round(corr(pcm[i],pcm[i+1]),3))
    os.makedirs(od,exist_ok=True)
    base=os.path.join(od,p.replace('/','_'))
    for i in range(0,len(pcm),2):
        r=pcm[i+1] if i+1<len(pcm) else pcm[i]; st=array.array('h',bytes(4*len(pcm[i]))); st[0::2]=pcm[i]; st[1::2]=r
        w=wave.open(f'{base}_{i//2}.wav','wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(rate); w.writeframes(st.tobytes()); w.close()
