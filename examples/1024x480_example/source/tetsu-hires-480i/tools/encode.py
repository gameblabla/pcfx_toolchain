#!/usr/bin/env python3
"""Offline HuC6261 mixed-grid encoder for independent 480i fields.

Sources: C6261 (1995) §§2.2--2.10; C6272_2 direct-CG; two HuC6270s in
8-bit expanded background mode (16x16 nibble combine). 1920-ish horizontal
bits are not promised: 1024 is an *output timing grid*, not 1024 color pixels.
"""
import argparse
from pathlib import Path
import sys
import numpy as np
from PIL import Image, ImageOps, ImageFilter
from scipy.spatial import cKDTree

for _up in Path(__file__).resolve().parents:
    if (_up/'PCFX_Skills/pcfx-yuv-palette/rgb_to_yuv.py').is_file():
        sys.path.insert(0, str(_up/'PCFX_Skills/pcfx-yuv-palette'))
        break
from rgb_to_yuv import illegal_allowed, rgb_to_yuv

TW, TH, KW, VW = 1024, 480, 256, 352
# KING 256 dots * 4 ticks = 1024; VDC 352 dots * 3 ticks = 1056.
# This specific 7-MHz HSR/HDR pair begins the VDC raster about 18
# mixer clocks before KING pixel zero (confirmed on a console, 2026-12-27).
VDC_ORIGIN = -18
TILE_BASE = 0x1000  # VDC word address; VDC tile IDs = TILE_BASE / 16 + tile number
TILES_W = VW // 8
TILES_PER_FIELD = 30 * TILES_W
PATTERN_WORDS = 2 * TILES_PER_FIELD * 16
PALETTE_IDS = np.array([x for x in range(1, 256) if (x & 15) != 0], dtype=np.uint8)

def yuv_from_rgb(rgb):
    f = rgb.astype(np.float32)
    r, g, b = f[..., 0], f[..., 1], f[..., 2]
    return np.stack((.299*r+.587*g+.114*b,
                     128-.168736*r-.331264*g+.5*b,
                     128+.5*r-.418688*g-.081312*b), axis=-1)

def rgb_from_yuv(a):
    y,u,v=a[...,0],a[...,1]-128,a[...,2]-128
    return np.clip(np.stack((y+1.402*v,
                             y-.344136*u-.714136*v,
                             y+1.772*u),-1),0,255)

def tint(u, v):
    u, v = u-128, v-128
    return np.stack((np.rint(1.402*v), np.rint(-.344136*u-.714136*v), np.rint(1.772*u)), -1)

def legal_king(king):
    """No red, green or blue outside 0..255 (a CRT smears those): U and V shared by two dots make some at hard
    edges. Per pair the saturation and brightness that change the least of what is seen (as rgb_to_yuv.legal_pair)."""
    pair = king.reshape(TH, KW//2, 2, 3)
    t = tint(pair[..., 1], pair[..., 2])
    rgb = pair[..., :1]+t
    bad = ((rgb < 0) | (rgb > 255)).any((2, 3))
    if not bad.any() or illegal_allowed():
        return king
    old = pair[bad]
    seen = np.clip(rgb[bad], 0, 255)
    best = np.full(len(old), np.inf)
    out = old.copy()
    for part in range(17):
        new = old.copy()
        new[..., 1:] = 128+np.rint((old[..., 1:]-128)*part/16)
        t = tint(new[..., 1], new[..., 2])
        lo, hi = np.maximum(1, -t.min(-1)), np.minimum(255, 255-t.max(-1))
        new[..., 0] = np.clip(old[..., 0], lo, np.maximum(lo, hi))
        err = (((new[..., :1]+t-seen)**2)@np.array([2., 4., 1.])).sum(1)
        better = (lo <= hi).all(1) & (err < best)
        best[better], out[better] = err[better], new[better]
    pair = pair.copy()
    pair[bad] = out
    return pair.reshape(king.shape)

def make_king_planes(target, overlay=None):
    # An opaque direct-color 16M BG0. Pixel Y is 8 bits; each pair shares U,V.
    visible = np.ones((TH,TW),dtype=np.float32) if overlay is None else (overlay == 0).astype(np.float32)
    out = np.zeros((TH,KW,3),dtype=np.float32)
    for row in range(TH):
        t = target[row]; w=visible[row]
        four_w=w.reshape(KW,4).sum(1)
        for chan in (0,):
            numer=(t[:,chan]*w).reshape(KW,4).sum(1)
            fallback=t[:,chan].reshape(KW,4).mean(1)
            out[row,:,chan]=np.where(four_w>.001,numer/np.maximum(four_w,1),fallback)
        eight_w=w.reshape(KW//2,8).sum(1)
        for chan in (1,2):
            numer=(t[:,chan]*w).reshape(KW//2,8).sum(1)
            fallback=t[:,chan].reshape(KW//2,8).mean(1)
            val=np.where(eight_w>.001,numer/np.maximum(eight_w,1),fallback)
            out[row,:,chan]=np.repeat(val,2)
    out[...,0]=np.clip(np.round(out[...,0]),1,255) # KING direct-YUV Y=0 is transparent
    out[...,1:]=np.clip(np.round(out[...,1:]),0,255)
    return legal_king(out)

def king_reconstruct(king):
    return np.repeat(king,4,axis=1)

def make_vdc_mask(target, king, colors, color_ids, threshold):
    bg=king_reconstruct(king)
    mask=np.zeros((TH,TW),dtype=np.uint8)
    result=np.zeros((TH,VW),dtype=np.uint8)
    xb = VDC_ORIGIN+3*np.arange(VW)[:,None]+np.arange(3)[None,:]
    valid=(xb>=0)&(xb<TW)
    safe=np.clip(xb,0,TW-1)
    weight=np.array([1.,.47,.47],dtype=np.float32)
    tree=cKDTree(colors*weight)
    for row in range(TH):
        desired=target[row,safe]
        b=bg[row,safe]
        avg=(desired*valid[:,:,None]).sum(axis=1)/np.maximum(valid.sum(axis=1)[:,None],1)
        # 4 nearest palette points, then select minimum *three-tick* error.
        _,cidx=tree.query(avg*weight,k=4)
        candidates=colors[cidx]
        err=np.sum(((desired[:,None,:,:]-candidates[:,:,None,:])*weight)**2 * valid[:,None,:,None],axis=(2,3))
        best=np.argmin(err,axis=1)
        gain=np.sum(((desired-b)*weight)**2 * valid[:,:,None],axis=(1,2)) - err[np.arange(VW),best]
        chosen=np.where(gain>threshold,color_ids[cidx[np.arange(VW),best]],0).astype(np.uint8)
        result[row]=chosen
        mask[row,xb[valid]]=np.broadcast_to(chosen[:,None],xb.shape)[valid]
    return result,mask

def tile_words(pixels):
    # 8x8 PC Engine/VDC bitplane layout: row0..7 planes0/1 then row0..7 planes2/3.
    words=[]
    for plane in (0,2):
        for y in range(8):
            word=0
            for x in range(8):
                p=int(pixels[y,x]); bit=7-x
                word|=((p>>plane)&1)<<bit
                word|=((p>>(plane+1))&1)<<(bit+8)
            words.append(word)
    return words

def pack_vdc(vdc, nibble):
    tiles=[]
    # 2 fields, each exactly 240 scanlines, separated by a 16-line gap.
    # Field 1 is scroll+256: same VRAM BAT, distinct line data.
    for field in (0,1):
        rows=vdc[field::2]  # 240x320, source rows 0,2 ... or 1,3 ...
        for ty in range(30):
            for tx in range(TILES_W):
                tile=rows[ty*8:ty*8+8,tx*8:tx*8+8]
                tiles.extend(tile_words(((tile>>nibble)&15)))
    assert len(tiles)==PATTERN_WORDS
    return np.array(tiles,dtype='<u2').tobytes()

def write_png(array,path):
    Image.fromarray(np.uint8(np.clip(np.round(array),0,255)),'RGB').save(path)

def main():
    a=argparse.ArgumentParser()
    a.add_argument('image',type=Path)
    a.add_argument('out',type=Path)
    a.add_argument('--fit',choices=('stretch','crop','contain'),default='stretch')
    a.add_argument('--threshold',type=float,default=300.)
    a.add_argument('--iterations',type=int,default=3)
    args=a.parse_args()
    args.out.mkdir(parents=True,exist_ok=True)
    im=Image.open(args.image).convert('RGB')
    if args.fit=='crop': im=ImageOps.fit(im,(TW,TH),method=Image.Resampling.LANCZOS)
    elif args.fit=='contain': im=ImageOps.pad(im,(TW,TH),method=Image.Resampling.LANCZOS,color=(0,0,0))
    else: im=im.resize((TW,TH),Image.Resampling.LANCZOS)
    target=yuv_from_rgb(np.array(im))
    # Optimize a shared 240-color palette, with index % 16 == 0 reserved for
    # transparent keyed pixels in the VDC expander's lower 4-bit plane.
    palimg=im.quantize(colors=len(PALETTE_IDS),method=Image.Quantize.MEDIANCUT)
    pal=palimg.getpalette()[:len(PALETTE_IDS)*3]
    pal_rgb=np.array(pal,dtype=np.float32).reshape(-1,3)
    pal_w=np.array([rgb_to_yuv(*(int(round(float(x))) for x in c)) for c in pal_rgb])
    pal_yuv=np.stack((np.maximum(pal_w>>8,1),pal_w&0xF0,(pal_w&15)<<4),-1).astype(np.float32)
    # All 512 TETSU palette entries, 0 = backdrop; bank 0 = VDC indexed plane.
    pal_words=np.zeros(256,dtype=np.uint16)
    pal_words[0]=0x0188
    for idx,color in zip(PALETTE_IDS,pal_yuv):
        y,u,v=map(int,color)
        pal_words[int(idx)]=(y<<8)|((u>>4)<<4)|(v>>4)
    colors=pal_yuv.astype(np.float32)
    king=make_king_planes(target)
    old=king_reconstruct(king).copy()
    vdc=np.zeros((TH,VW),dtype=np.uint8)
    for i in range(max(1,args.iterations)):
        vdc,mask=make_vdc_mask(target,king,colors,PALETTE_IDS,args.threshold)
        king=make_king_planes(target,mask)
        print('iteration',i+1,'VDC opaque fraction',round(np.mean(vdc!=0)*100,2),'%')
    # Approximate actual displayed RGB, before any analog bandwidth filtering.
    mixed=king_reconstruct(king).copy()
    for row in range(TH):
        m=vdc[row]; use=m!=0
        bx=VDC_ORIGIN+3*np.flatnonzero(use)[:,None]+np.arange(3)[None,:]
        colors_row=pal_yuv[np.searchsorted(PALETTE_IDS,m[use])]
        valid=(bx>=0)&(bx<TW)
        mixed[row,bx[valid]]=np.broadcast_to(colors_row[:,None,:],(len(colors_row),3,3))[valid]
    kingrgb=rgb_from_yuv(old); mixedrgb=rgb_from_yuv(mixed)
    write_png(mixedrgb,args.out/'predicted_1024x480.png')
    write_png(kingrgb,args.out/'king_only_1024x480.png')
    write_png(np.array(im),args.out/'source_resampled_1024x480.png')
    # Bitstream: KING 16M BG0, field0 rows 0..239 and field1 rows 256..495.
    # The hardware 16M direct-CG layout is [Y0:Y1][U:V] per pair.
    kingwords=np.zeros((512,256),dtype='<u2')
    for field in (0,1):
        rows=king[field::2]  # 240x256
        for y in range(240):
            yy=(field*256)+y
            for x in range(0,256,2):
                y0=int(rows[y,x,0]);y1=int(rows[y,x+1,0])
                u=int(rows[y,x,1]);v=int(rows[y,x,2])
                kingwords[yy,x]=(y0<<8)|y1
                kingwords[yy,x+1]=(u<<8)|v
    king_bytes=kingwords.tobytes()
    vdc0=pack_vdc(vdc,4) # high nibble from VDC0
    vdc1=pack_vdc(vdc,0) # low nibble from VDC1
    # Keep each segment sector-aligned for reliable CD DMA.
    def pad(data):return data+b'\x00'*((-len(data))%2048)
    chunks=[pad(king_bytes),pad(vdc0),pad(vdc1)]
    (args.out/'still.bin').write_bytes(b''.join(chunks))
    with (args.out/'still_meta.h').open('w') as o:
        o.write('#ifndef TETSU_HIRES_META_H\n#define TETSU_HIRES_META_H\n')
        o.write('#define KING_SECTORS %du\n'%(len(chunks[0])//2048))
        o.write('#define VDC_SECTORS %du\n'%(len(chunks[1])//2048))
        o.write('#define VDC_PATTERN_WORDS %du\n'%PATTERN_WORDS)
        o.write('#define TOTAL_STILL_BYTES %du\n'%sum(map(len,chunks)))
        o.write('static const unsigned short still_palette[256] = {\n')
        for j in range(0,256,8):
            o.write(' '+', '.join('0x%04Xu'%v for v in pal_words[j:j+8])+',\n')
        o.write('};\n#endif\n')
    err0=np.mean((kingrgb-np.array(im,dtype=np.float32))**2)
    err1=np.mean((mixedrgb-np.array(im,dtype=np.float32))**2)
    print('KING-only RGB MSE',round(float(err0),2),'composed MSE',round(float(err1),2))
    print('full 480 independent rows; CD payload:',sum(map(len,chunks)),'bytes')

if __name__=='__main__':main()
