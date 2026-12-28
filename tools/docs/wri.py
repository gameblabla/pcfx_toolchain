"""Windows Write (.WRI) reader: text in cp932, character/paragraph formats, fonts, pictures."""
import re,struct
NEC=re.compile(rb'(?:[\x81-\x9f\xe0-\xfc][\x40-\xfc]|[\x00-\xff])',re.S)
def sjis(b):
    # cp932 plus the PC-98 line-drawing characters (86A2-86ED = U+2500-U+254B), which cp932 lacks
    return ''.join(chr(0x2500+c[1]-0xA2) if len(c)==2 and c[0]==0x86 and 0xA2<=c[1]<=0xED else c.decode('cp932','replace') for c in NEC.findall(b))
def u16(b,o): return struct.unpack_from('<H',b,o)[0]
def s16(b,o): return struct.unpack_from('<h',b,o)[0]
def u32(b,o): return struct.unpack_from('<I',b,o)[0]
class Wri:
    def __init__(s,path):
        d=s.d=open(path,'rb').read()
        assert u16(d,0) in (0xBE31,0xBE32)
        s.fcMac=u32(d,14)
        s.pnPara,s.pnFntb,s.pnSep,s.pnSetb,s.pnPgtb,s.pnFfntb=struct.unpack_from('<6H',d,18)
        s.pnMac=u16(d,96)
        pnChar=(s.fcMac+127)//128
        s.fonts=s._fonts(); s.chars=s._fkp(pnChar,s.pnPara,'c'); s.paras=s._fkp(s.pnPara,s.pnFntb,'p')
        s.sep=d[s.pnSep*128:s.pnSep*128+34] if s.pnSep!=s.pnSetb else b''
    def _fonts(s):
        if s.pnFfntb>=s.pnMac: return []
        d=s.d;o=s.pnFfntb*128;n=u16(d,o);o+=2;out=[]
        while len(out)<n and o+2<=len(d):
            cb=u16(d,o)
            if cb==0: break
            if cb==0xFFFF: o=(o//128+1)*128; continue
            e=d[o+2:o+2+cb]; out.append((e[0]&0x70,e[1:].split(b'\0')[0].decode('cp932','replace'))); o+=2+cb
        return out
    def _fkp(s,a,b,k):
        out=[]
        for pn in range(a,b):
            pg=s.d[pn*128:pn*128+128]; fc=u32(pg,0); n=pg[127]
            for i in range(n):
                lim=u32(pg,4+i*6); off=u16(pg,8+i*6); pr=b''
                if off!=0xFFFF and 4+off<127: c=pg[4+off]; pr=pg[5+off:5+off+c]
                out.append((fc,lim,s._chp(pr) if k=='c' else s._pap(pr))); fc=lim
        return out
    def _chp(s,p):
        b=bytearray([1,0,24,0,0,0]); b[:len(p[:6])]=p[:6]
        f=(b[1]>>2)|((b[4]&7)<<6)
        return dict(b=b[1]&1,i=b[1]>>1&1,font=s.fonts[f][1] if f<len(s.fonts) else '',hps=b[2],u=b[3]&1,pos=struct.unpack('b',bytes([b[5]]))[0])
    def _pap(s,p):
        b=bytearray(78); struct.pack_into('<H',b,10,240); b[:len(p)]=p[:78]
        tabs=[]
        for i in range(14):
            t=u16(b,22+i*4)
            if not t: break
            tabs.append((t,b[24+i*4]&3))
        return dict(jc=b[1]&3,right=s16(b,4),left=s16(b,6),left1=s16(b,8),line=u16(b,10),hf=b[16]&1,rhc=b[16]>>1&3,hdr=b[16]&6,gfx=b[16]>>4&1,tabs=tabs)
    def runs(s,a,b):
        out=[]
        for f,l,c in s.chars:
            x,y=max(a,f),min(b,l)
            if x<y: out.append((x,y,c))
        return out
    def items(s):
        """('p',pap,[(chp,text)]) and ('g',pap,offset,bytes)"""
        out=[]
        for f,l,p in s.paras:
            f=max(f,128); l=min(l,s.fcMac)
            if f>=l: continue
            raw=s.d[f:l]
            if p['gfx']: out.append(('g',p,f,raw)); continue
            rr=[];pend=b''
            for x,y,c in s.runs(f,l):
                t=pend+s.d[x:y]; pend=b''
                # a double-byte character can be cut by a run
                i=0
                while i<len(t):
                    if 0x81<=t[i]<=0x9f or 0xe0<=t[i]<=0xfc: i+=2
                    else: i+=1
                if i>len(t): pend=t[-1:]; t=t[:-1]
                rr.append((c,sjis(t)))
            out.append(('p',p,rr))
        return out
    @staticmethod
    def pic(raw):
        mm,xe,ye=struct.unpack_from('<3H',raw,0)
        h=dict(mm=mm,x=xe,y=ye,dxaOffset=u16(raw,8),dxa=u16(raw,10),dya=u16(raw,12),cbHeader=u16(raw,30),cb=u32(raw,32),mx=u16(raw,36),my=u16(raw,38),bm=struct.unpack_from('<HhhhBBI',raw,16)[:6])
        return h,raw[h['cbHeader'] or 40:]
