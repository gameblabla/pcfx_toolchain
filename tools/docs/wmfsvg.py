"""Placeable WMF -> SVG for the record types the Write manuals use. Text is Shift-JIS."""
import struct,base64,io
from html import escape
from wri import sjis,u16,s16,u32
from PIL import Image
def col(v): return '#%02x%02x%02x'%(v&255,v>>8&255,v>>16&255)
def dib_png(dib):
    n=u32(dib,32) or (1<<u16(dib,14) if u16(dib,14)<=8 else 0)
    im=Image.open(io.BytesIO(b'BM'+struct.pack('<IHHI',14+len(dib),0,0,14+u32(dib,0)+4*n)+dib)).convert('RGB')
    b=io.BytesIO();im.save(b,'PNG',optimize=True);return base64.b64encode(b.getvalue()).decode(),im.size
def cells(s): return sum(1 if ord(c)<0x80 or 0xff61<=ord(c)<=0xff9f else 2 for c in s)
unknown={}
def convert(d,uid='c'):
    d=d[22:];o=18;out=[];objs=[];ncl=0
    st=dict(org=(0,0),ext=None,pos=(0,0),tc='#000000',bc='#ffffff',bk=2,ta=0,extra=0,pen=('#000000',0,0),br='#ffffff',font=(12,0,400,0,0,'',0),clip=None,wo=(0,0),we=None,vp=None)
    stack=[];ext0=None;org0=None
    def pt(x,y): return x,y
    def cl(): return ''
    def tr(): return st['vp'][0]/st['we'][0],st['vp'][1]/st['we'][1]
    def emit(e):
        kx,ky=tr();ox,oy=st['wo']
        if (kx,ky,ox,oy)!=(1,1,0,0): e=f'<g transform="matrix({kx:.6g} 0 0 {ky:.6g} {-ox*kx:.6g} {-oy*ky:.6g})">{e}</g>'
        if st['clip']:
            i=clips.setdefault(st['clip'],f'{uid}{len(clips)}'); e=f'<g clip-path="url(#{i})">{e}</g>'
        out.append(e)
    def pen():
        c,w,s=st['pen']
        if s==5: return 'stroke="none"'
        da={1:'stroke-dasharray="%d %d"',2:'stroke-dasharray="%d %d"',3:'stroke-dasharray="%d %d"',4:'stroke-dasharray="%d %d"'}.get(s,'')
        k=max(w,U/abs(tr()[0]));
        return f'stroke="{c}" stroke-width="{k}" '+(da%((k*6,k*3) if s==1 else (k*2,k*2)) if da else '')
    # window extent first, to size hairlines
    p=o
    while p+6<=len(d):
        n,f=struct.unpack_from('<IH',d,p)
        if n<3 or f==0:break
        if f==0x20c and ext0 is None: ext0=(s16(d,p+8),s16(d,p+6))
        if f==0x20b and org0 is None: org0=(s16(d,p+8),s16(d,p+6))
        p+=n*2
    if not ext0 or not ext0[0] or not ext0[1]: ext0=(1000,1000); unknown['noext']=unknown.get('noext',0)+1
    org0=org0 or (0,0); W,H=abs(ext0[0]),abs(ext0[1]); U=max(W/900,.05); clips={}; st['we']=ext0; st['vp']=(W,H); st['wo']=org0
    def text(x,y,s,dx=None):
        h,w,wt,it,ul,face,esc=st['font']; em=abs(h) or 12
        half=w if w else em/2
        adv=[]
        if not s.strip('\0'): return
        s=s.replace('\0','').replace('\ufffd','')  # some labels are cut inside a double-byte character
        width=sum(dx) if dx else cells(s)*half+len(s)*st['extra']
        ta=st['ta']
        if ta&1: x,y=st['pos']
        a=ta&6; x0=x-(width if a==2 else width/2 if a==6 else 0)
        v=ta&24; yb=y if v==24 else y-em*.14 if v==8 else y+em*.86
        if ta&1: st['pos']=(x+width,y)
        if not s.strip(): return
        if st['bk']==2 and st['bc']!='#ffffff': emit(f'<rect x="{x0}" y="{yb-em*.86}" width="{width}" height="{em}" fill="{st["bc"]}"{cl()}/>')
        lead=len(s)-len(s.lstrip(' \u3000')); 
        if lead and not dx: k=cells(s[:lead])*half+lead*st['extra']; x0+=k;width-=k;s=s[lead:]
        t=s.rstrip(' \u3000')
        if t!=s and not dx: width-=cells(s[len(t):])*half+(len(s)-len(t))*st['extra']; s=t
        g='Gothic' if 'ゴ' in face or 'System' in face else ''
        rot=f' transform="rotate({-esc/10} {x} {y})"' if esc else ''
        emit(f'<text x="{x0:.1f}" y="{yb:.1f}" font-size="{em}" textLength="{max(width,1):.1f}" lengthAdjust="spacingAndGlyphs" fill="{st["tc"]}" class="t{g}"'+(' font-weight="bold"' if wt>=600 else '')+(' text-decoration="underline"' if ul else '')+rot+cl()+f' xml:space="preserve">{escape(s)}</text>')
    def add(x):
        for i,v in enumerate(objs):
            if v is None: objs[i]=x;return
        objs.append(x)
    while o+6<=len(d):
        n,f=struct.unpack_from('<IH',d,o)
        if n<3 or f==0:break
        a=d[o+6:o+n*2]; q=lambda i:s16(a,i*2)
        if f==0x12d:
            x=objs[u16(a,0)] if u16(a,0)<len(objs) else None
            if x and x[0] in st: st[x[0]]=x[1]
        elif f==0x1f0:
            if u16(a,0)<len(objs): objs[u16(a,0)]=None
        elif f==0x2fc: add(('br','none' if u16(a,0)==1 else col(u32(a,2))))
        elif f==0x2fa: add(('pen',(col(u32(a,6)),q(1),u16(a,0)&15)))
        elif f==0x2fb: add(('font',(q(0),q(1),q(4),a[10],a[11],a[18:].split(b'\0')[0].decode('cp932','replace'),q(2))))
        elif f==0x142:
            dib=a[4:]; b,sz=dib_png(dib) if len(dib)>40 else ('',0); add(('br','#c0c0c0'))
        elif f==0xf7: add(('pal',0))
        elif f==0x209: st['tc']=col(u32(a,0))
        elif f==0x201: st['bc']=col(u32(a,0))
        elif f==0x102: st['bk']=q(0)
        elif f==0x12e: st['ta']=u16(a,0)
        elif f==0x108: st['extra']=q(0)
        elif f==0x20b: st['wo']=(q(1),q(0))
        elif f==0x20c: st['we']=(q(1) or 1,q(0) or 1)
        elif f==0x412: st['vp']=(st['vp'][0]*q(3)/q(2),st['vp'][1]*q(1)/q(0))
        elif f==0x1e: stack.append(dict(st))
        elif f==0x127:
            if stack: st=stack.pop()
        elif f==0x416:
            kx,ky=tr();ox,oy=st['wo'];r=((q(3)-ox)*kx,(q(2)-oy)*ky,(q(1)-ox)*kx,(q(0)-oy)*ky);c=st['clip']
            st['clip']=(max(r[0],c[0]),max(r[1],c[1]),min(r[2],c[2]),min(r[3],c[3])) if c else r
        elif f==0x214: st['pos']=(q(1),q(0))
        elif f==0x213:
            x,y=st['pos'];X,Y=q(1),q(0); emit(f'<path d="M{x} {y}L{X} {Y}" fill="none" {pen()}{cl()}/>'); st['pos']=(X,Y)
        elif f in(0x324,0x325):
            c=q(0);P=' '.join(f'{q(1+2*i)},{q(2+2*i)}' for i in range(c))
            emit(f'<poly{"gon" if f==0x324 else "line"} points="{P}" fill="{st["br"] if f==0x324 else "none"}" {pen()}{cl()}/>')
        elif f in(0x41b,0x61c):
            k=2 if f==0x61c else 0;b,r,t,l=q(k),q(k+1),q(k+2),q(k+3)
            emit(f'<rect x="{min(l,r)}" y="{min(t,b)}" width="{abs(r-l)}" height="{abs(b-t)}" '+(f'rx="{q(1)/2}" ' if k else '')+f'fill="{st["br"]}" {pen()}{cl()}/>')
        elif f==0x61d:
            rop=u32(a,0);h,w,y,x=q(2),q(3),q(4),q(5)
            c={0x42:'#000000',0xff0062:'#ffffff'}.get(rop&0xffffff,st['br'])
            if w<0:x+=w;w=-w
            if h<0:y+=h;h=-h
            if c!='none': emit(f'<rect x="{x}" y="{y}" width="{max(w,U)}" height="{max(h,U)}" fill="{c}"{cl()}/>')
        elif f==0x521:
            c=u16(a,0);e=2+(c+1)//2*2; text(s16(a,e+2),s16(a,e),sjis(a[2:2+c]))
        elif f==0xa32:
            y,x,c,op=q(0),q(1),u16(a,4),u16(a,6);e=8
            if op&6:
                l,t,r,b=struct.unpack_from('<4h',a,8);e=16
                if op&2 and st['bc']!='#ffffff': emit(f'<rect x="{l}" y="{t}" width="{r-l}" height="{b-t}" fill="{st["bc"]}"/>')
            s=a[e:e+c];e+=(c+1)//2*2;dx=None
            if len(a)>=e+2*c and c: dx=list(struct.unpack_from(f'<{c}h',a,e))
            text(x,y,sjis(s),dx)
        elif f==0xf43:
            h,w,y,x=q(7),q(8),q(9),q(10)
            try: b,sz=dib_png(a[22:]); emit(f'<image x="{min(x,x+w)}" y="{min(y,y+h)}" width="{abs(w)}" height="{abs(h)}" preserveAspectRatio="none" href="data:image/png;base64,{b}"/>')
            except Exception as ex: unknown['dib '+str(ex)[:40]]=1
        elif f in(0x20a,0x231,0x626,0x104,0x234,0x35,0x107): pass
        else: unknown[hex(f)]=unknown.get(hex(f),0)+1
        o+=n*2
    defs=''.join(f'<clipPath id="{i}"><rect x="{c[0]:.2f}" y="{c[1]:.2f}" width="{max(c[2]-c[0],0):.2f}" height="{max(c[3]-c[1],0):.2f}"/></clipPath>' for c,i in clips.items())
    return W,H,f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" %s>'+defs+''.join(out).replace('%','%%')+'</svg>'
