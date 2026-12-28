#!/usr/bin/env python3
"""Convert the Japanese manuals (Windows Write .WRI and Shift-JIS .TXT) to PDF.

    tools/docs/wri2pdf.py [-o OUTDIR] FILE...
    tools/docs/wri2pdf.py --text FILE     # UTF-8 text on stdout, figure labels included

Needs Pillow, Chromium and the Noto Sans (Mono) CJK JP fonts. LibreOffice is no
substitute: it reads most of these files with the wrong character set.
"""
import argparse,base64,concurrent.futures,io,os,re,shutil,struct,subprocess,sys,tempfile
from html import escape,unescape
from PIL import Image
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import wmfsvg
from wri import Wri,sjis,u16,u32
CHROMIUM=shutil.which('chromium') or shutil.which('google-chrome') or 'chromium'
def ole(b,o=0):
    fmt=u32(b,o+4);o+=8
    if fmt==0: return None
    def st(o):
        l=u32(b,o);return b[o+4:o+4+max(l-1,0)],o+4+l
    name,o=st(o)
    if fmt==2:
        _,o=st(o);_,o=st(o);l=u32(b,o);return ole(b,o+4+l) or (name,0,0,b[o+4:o+4+l])
    W,H,l=struct.unpack_from('<iiI',b,o);return name,abs(W),abs(H),b[o+12:o+12+l]
def bmp(dib):
    n=u32(dib,32) or (1<<u16(dib,14) if u16(dib,14)<=8 else 0);return b'BM'+struct.pack('<IHHI',14+len(dib),0,0,14+40+4*n)+dib
def figure(raw):
    """One Write picture: (width, height, svg or img markup with a %s for its style)."""
    h,b=Wri.pic(raw)
    if h['mm']==0xe4:
        name,W,H,m=ole(b)
        if name==b'METAFILEPICT': m=m[8:]
        elif name==b'DIB' or b'BM' in m[:40]:
            im=Image.open(io.BytesIO(bmp(m) if name==b'DIB' else m[m.index(b'BM'):])); b=io.BytesIO(); im.convert('RGB').save(b,'PNG')
            return h,*im.size,'<img %s src="data:image/png;base64,'+base64.b64encode(b.getvalue()).decode()+'">'
        else: raise ValueError(name)
    else: m=b
    figure.n+=1
    return (h,*wmfsvg.convert(b'\0'*22+m,f'f{figure.n}_'))
figure.n=0
def cw(c): return .5 if ord(c)<0x80 or 0xff61<=ord(c)<=0xff9f else 1
def build(path,out):
    n=os.path.basename(path).split('.')[0]; h=[]
    if path.endswith('.TXT'):
        t=sjis(open(path,'rb').read()).replace('\r\n','\n').replace('\x1a','');W,H,L,T,TW,TH=595,842,43,40,512,760
        fs=min(10.5,2*TW/max(sum(cw(c)*2 for c in l.expandtabs(8)) for l in t.split('\n')))
        body=f'<pre style="font-size:{fs}pt">'+escape(t.expandtabs(8))+'</pre>'
    else:
        w=Wri(path);s=[u16(w.sep,i)/20 for i in range(1,17,2)];yM,xM,_,T,TH,L,TW=[u16(w.sep,i)/20 for i in(3,5,7,9,11,13,15)]
        W,H=xM,yM
        # long lines in program listings would wrap in the original too
        for x in w.items():
            if x[0]=='g':
                hd,fw,fh,svg=figure(x[3])
                gw,gh=hd['dxa']/20*(hd['mx'] or 1000)/1000,hd['dya']/20*(hd['my'] or 1000)/1000
                if hd['mm']!=0xe4: gw,gh=hd['x']*72/2540,hd['y']*72/2540
                if gw<5 or gh<5: gw,gh=fw*.75,fh*.75
                z=min(1,TW/gw,(TH-5)/gh); gw*=z;gh*=z
                al={1:'center',2:'right'}.get(x[1]['jc'],'left')
                h.append(f'<div class="g" style="text-align:{al};margin-left:{hd["dxaOffset"]/20 if gw+hd["dxaOffset"]/20<=TW else 0}pt">'+svg%f'style="width:{gw:.1f}pt;height:{gh:.1f}pt" preserveAspectRatio="none"'+'</div>');continue
            p,rr=x[1],x[2]
            if p['hdr']: continue
            full=''.join(b for _,b in rr); 
            segs=[];pos=p['left']/20+p['left1']/20; stops=[a/20 for a,_ in p['tabs']]; brk=False
            for c,t in rr:
                sz=c['hps']/2; css=[]
                if sz!=12: css.append(f'font-size:{sz}pt')
                if c['b']: css.append('font-weight:bold')
                if c['i']: css.append('font-style:italic')
                if c['u']: css.append('text-decoration:underline')
                if c['pos']: css.append(f'vertical-align:{"sub" if c["pos"]<0 else "super"};line-height:0')
                if 'ｺﾞ' in c['font'] or 'ゴ' in c['font']: css.append('font-family:G')
                o='';
                for ch in t:
                    if ch=='\t':
                        nx=next((a for a in stops if a>pos+.5),None)
                        if nx is None: nx=(int((pos+.5)//36)+1)*36
                        o+=f'<i class="t" style="width:{nx-pos:.2f}pt">\t</i>';pos=nx
                    elif ch=='\x0c': o+='\x0c'
                    elif ch in '\r\n\x1f\0': pass
                    elif ord(ch)<32: pass
                    else:
                        a=cw(ch)*sz; pos+=a
                        # box-drawing glyphs must be full width
                        o+=f'<b class="x">{ch}</b>' if 0x2500<=ord(ch)<0x2580 else escape(ch)
                        if pos>TW-p['right']/20+.1: pos=p['left']/20+a
                segs.append((';'.join(css),o))
            line=''.join(f'<span style="{c}">{o}</span>' if c else o for c,o in segs)
            hang=f'padding-left:{p["left"]/20}pt;text-indent:{p["left1"]/20}pt;' if p['left'] or p['left1'] else ''
            al={1:'text-align:center;',2:'text-align:right;'}.get(p['jc'],'')
            for i,part in enumerate(line.split('\x0c')):
                if i:h.append('<div class="pb"></div>')
                if part or not i and '\x0c' not in line: h.append(f'<p style="{hang}{al}">{part or "&#8203;"}</p>')
        body='\n'.join(h)
    css=f'''@page{{size:{W}pt {H}pt;margin:{T}pt {max(W-L-TW,0):.1f}pt {max(H-T-TH,20):.1f}pt {L}pt;@bottom-center{{content:"{n}  -  " counter(page);font:8pt "Noto Sans CJK JP"}}}}
@font-face{{font-family:G;src:local("Noto Sans Mono CJK JP")}}
body{{margin:0;font:12pt "Noto Sans Mono CJK JP";line-height:1.2;font-variant-ligatures:none;font-kerning:none;font-feature-settings:"palt" 0,"kern" 0}}
p{{margin:0;white-space:pre-wrap;word-break:break-all;line-break:anywhere;min-height:1.2em}}pre{{font-family:"Noto Sans Mono CJK JP";margin:0;line-height:1.25}}
.g{{break-inside:avoid;line-height:0}}.pb{{break-after:page}}i.t{{display:inline-block;overflow:hidden;height:1em;vertical-align:bottom;text-indent:0;font-style:normal}}b.x{{display:inline-block;width:1em;font-weight:inherit;text-indent:0;text-align:center}}
svg text{{font-family:"Noto Sans CJK JP"}}svg{{overflow:hidden}}'''
    with tempfile.TemporaryDirectory() as tmp:
        with open(f'{tmp}/{n}.html','w') as f: f.write(f'<!DOCTYPE html><html lang="ja"><meta charset="utf-8"><title>{n}</title><style>{css}</style><body>{body}</body></html>')
        subprocess.run([CHROMIUM,'--headless','--no-sandbox','--disable-gpu',f'--user-data-dir={tmp}/profile','--no-pdf-header-footer',f'--print-to-pdf={out}/{n}.pdf',f'file://{tmp}/{n}.html'],capture_output=True,check=True,timeout=120)
    return n
def text(path):
    if path.upper().endswith('.TXT'): return sjis(open(path,'rb').read())
    o=[];k=0
    for x in Wri(path).items():
        if x[0]=='p': o.append(''.join(t for _,t in x[2]))
        else:
            k+=1; labels=re.findall(r'<text x="([-\d.]+)" y="([-\d.]+)"[^>]*>([^<]*)<',figure(x[3])[3])
            rows={}
            for a,b,t in labels: rows.setdefault(round(float(b)),[]).append((float(a),unescape(t).strip()))
            o.append(f'[Figure {k}]\n'+''.join('  '+' | '.join(t for _,t in sorted(rows[y]))+'\n' for y in sorted(rows)))
    return ''.join(o).replace('\r\n','\n').replace('\r','\n')
def main():
    ap=argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-o','--out',default='.');ap.add_argument('--text',action='store_true');ap.add_argument('files',nargs='+');a=ap.parse_args()
    if a.text:
        for f in a.files: sys.stdout.write(text(f))
        return
    os.makedirs(a.out,exist_ok=True)
    with concurrent.futures.ProcessPoolExecutor(4) as ex:
        for n in ex.map(build,a.files,[os.path.abspath(a.out)]*len(a.files)): print(n)
if __name__=='__main__': main()
