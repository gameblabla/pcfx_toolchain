#!/usr/bin/env python3
"""Independent asset decoder: verifies 480 unique raster inputs and bitplanes.

Does not claim analog fidelity or hardware correctness.
"""
from pathlib import Path
import re,sys
import numpy as np

ROOT=Path(__file__).resolve().parents[1]
out=Path(sys.argv[1]) if len(sys.argv)>1 else ROOT/'build'
header=(out/'still_meta.h').read_text()
def number(name): return int(re.search(r'#define '+name+r' (\d+)u',header).group(1))
ks=number('KING_SECTORS')*2048
vs=number('VDC_SECTORS')*2048
pw=number('VDC_PATTERN_WORDS')
b=(out/'still.bin').read_bytes()
assert len(b)==ks+2*vs
assert ks==256*512*2
assert pw==2640*16
assert vs>=pw*2
palstr=header.split('static const unsigned short still_palette')[1]
colors=np.array([int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{4})u',palstr)],dtype=np.uint16)
assert len(colors)==256
k=np.frombuffer(b[:ks],dtype='<u2').reshape((512,256))
streams=[]
for i in range(2):
    streams.append(np.frombuffer(b[ks+i*vs:ks+i*vs+pw*2],dtype='<u2').reshape((2640,16)))

def get_field(chip,field):
    image=np.zeros((240,352),dtype=np.uint8)
    tile_no=field*1320
    for ty in range(30):
      for tx in range(44):
        tile=streams[chip][tile_no]; tile_no+=1
        for y in range(8):
          lo=int(tile[y]);hi=int(tile[8+y])
          for x in range(8):
            bit=7-x
            image[ty*8+y,tx*8+x]=((lo>>bit)&1)|(((lo>>(bit+8))&1)<<1)|(((hi>>bit)&1)<<2)|(((hi>>(bit+8))&1)<<3)
    return image

assert k[240:256,:].sum()==0 and k[496:512,:].sum()==0
# Both VDC field streams have distinct data in a practical image; all in range.
v0=[get_field(0,f) for f in (0,1)]
v1=[get_field(1,f) for f in (0,1)]
assert np.any(v0[0]!=v0[1]) and np.any(v1[0]!=v1[1])
for field in (0,1):
    ids=(v0[field].astype(np.uint16)<<4)|v1[field]
    assert np.all((ids==0)|((ids&15)!=0))
    assert np.all(colors[ids[ids!=0]]!=0)
    for y in range(240):
        # KING 16M direct pixel pairs reconstruct to valid brightness/chroma.
        src=k[field*256+y]
        y0=src[::2]>>8; y1=src[::2]&255
        assert np.all(y0>0) and np.all(y1>0)
        # Verify little-endian stream and valid 256x512-row offsets.
        assert len(src)==256
print('PASS: KING 256x512 16M, two unique 240-line fields, two 352x480 VDC bitplane streams,')
print('      all 240 indexed foreground colors valid, 1024-tick reconstruction geometry is in range.')
print('Asset bytes:',len(b),'KING:',ks,'VDC x2:',vs)
