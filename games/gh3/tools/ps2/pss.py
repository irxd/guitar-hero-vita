import sys,os,struct
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import iso
FR={1:'23.976',2:'24',3:'25',4:'29.97',5:'30',6:'50',7:'59.94',8:'60'}
for p in sorted(iso.files):
    if not p.endswith('.PSS'): continue
    sz=iso.files[p][0]
    d=iso.read(p,0,0x40000)
    i=d.find(b'\x00\x00\x01\xb3')
    w=h=fr=br=None
    if i>=0:
        b=d[i+4:i+12]; w=(b[0]<<4)|(b[1]>>4); h=((b[1]&15)<<8)|b[2]; fr=FR.get(b[3]&15); br=((b[4]<<10)|(b[5]<<2)|(b[6]>>6))*400
    j=d.find(b'SShd'); aud='none'
    if j>=0:
        fmt,rate,ch,il=struct.unpack('<iIiI',d[j+8:j+24]); aud=f'SShd fmt={fmt} rate={rate} ch={ch} interleave={il}'
    streams=set()
    k=0
    while True:
        k=d.find(b'\x00\x00\x01',k)
        if k<0 or k+4>len(d): break
        sid=d[k+3]
        if sid>=0xBD: streams.add(hex(sid))
        k+=3
    # count GOP/pictures roughly over whole file for duration: count picture start codes (00 00 01 00)
    full=iso.read(p); pics=full.count(b'\x00\x00\x01\x00')
    dur=pics/float(fr) if fr else 0
    print(f'{p}\t{sz}\t{w}x{h}\t{fr}fps\tbr={br}\t{aud}\tstreams={sorted(streams)}\tpics~{pics}\tdur~{dur:.1f}s')
