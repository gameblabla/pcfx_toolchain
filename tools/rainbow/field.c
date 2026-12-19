// Host-side RAINBOW field encoder. Tables come from rainbow_codec.py.
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "tables.h"

typedef struct { unsigned bits, count, pos; uint8_t *out; } Writer;
static void put(Writer *w, unsigned code, int n) {
    w->bits = (w->bits << n) | code;
    w->count += n;
    while (w->count >= 8) {
        w->count -= 8;
        uint8_t b = w->bits >> w->count;
        w->out[w->pos++] = b;
        if (b == 255) w->out[w->pos++] = 0;
    }
}
static void symbol(Writer *w, const int table[][2], int i) {
    put(w, table[i][0], table[i][1]);
}
static int value(Writer *w, const int table[][2], int run, int v) {
    int size = v ? 32 - __builtin_clz(abs(v)) : 0;
    int index = run*16 + size;
    if (!table[index][1]) return 0;
    symbol(w, table, index);
    put(w, v < 0 ? v + (1<<size)-1 : v, size);
    return 1;
}


// Keep the error on each 8x8 edge in the DCT domain along that edge.
// A one-dimensional inverse transform suffices: the orthogonal transform
// along the other axis preserves the squared jump across the seam.
typedef struct { float right[8], bottom[8]; } Edges;

static int gap_bits(const int ac[][2], int i, int next, int magnitude) {
    if(next==64) return i==63?0:5; // end of block
    int run=next-i-1;
    int bits=32-__builtin_clz(magnitude);
    int len=ac[16*(run%16)+bits][1];
    return len ? len+bits+(run/16)*ac[16][1] : 10000;
}

// Refine the AC trellis result, accounting for the actual errors of the
// blocks above and to the left. On the other two sides target zero error
// until the neighbor is coded. Test adjacent levels and removal, including
// the exact bit cost of splitting or joining the two surrounding runs.
static void refine(const float *a, const uint8_t *q, float lambda, const int ac[][2],
                   int *levels, float dc_error, Edges *above, Edges *left) {
    float l[8],t[8],r[8]={0},b[8]={0};
    for(int i=0;i<8;i++) {
        l[i]=-left->right[i];
        t[i]=-above->bottom[i];
    }
    for(int i=0;i<64;i++) {
        int j=zig[i], x=j%8, y=j/8;
        float e=i?levels[i]*q[j]-a[j]:dc_error;
        l[y]+=2*basis[x][0]*e;
        r[y]+=2*basis[x][7]*e;
        t[x]+=2*basis[y][0]*e;
        b[x]+=2*basis[y][7]*e;
    }
    const float weight=.65f;
    int next=64, prev=63;
    for(int i=63;i>=1;i--) {
        if(prev>=i) {
            prev=i-1;
            while(prev && !levels[prev]) prev--;
        }
        int j=zig[i], x=j%8, y=j/8, old=levels[i];
        float h=2*basis[x][0], v=2*basis[y][0];
        float hx=2*basis[x][7], vy=2*basis[y][7];
        float grad=old*q[j]-a[j]+weight*(h*l[y]+hx*r[y]+v*t[x]+vy*b[x]);
        float norm=1+2*weight*(h*h+v*v);
        float step=q[j];
        int mag=next==64?0:abs(levels[next]);
        int merge=gap_bits(ac,prev,next,mag);
        int split=gap_bits(ac,i,next,mag);
        int best=old;
        float low=lambda*(old?gap_bits(ac,prev,i,abs(old))+split:merge);
        int candidates[]={0,old-1,old+1};
        for(int k=0;k<3;k++) {
            int m=candidates[k];
            if(m==old || abs(m)>511) continue;
            float d=(m-old)*step;
            int bits=m?gap_bits(ac,prev,i,abs(m))+split:merge;
            float cost=d*(2*grad+norm*d)+lambda*bits;
            if(cost<low) { low=cost; best=m; }
        }
        float d=(best-old)*step;
        l[y]+=h*d;
        r[y]+=hx*d;
        t[x]+=v*d;
        b[x]+=vy*d;
        levels[i]=best;
        if(best) next=i;
    }
    memcpy(left->right,r,sizeof r);
    memcpy(above->bottom,b,sizeof b);
}

// Shortest path through the nonzero AC positions. A jump pays for the
// intervening zeros, including any 16-zero escapes. Measure distortion
// relative to omitting everything, so a skipped coefficient costs zero.
// err (optional) receives each AC coefficient's reconstruction minus a.
static void block(Writer *w, const float *a, const uint8_t *q, float lambda,
                  const int ac[][2], float *err, float dc_error, Edges *above, Edges *left) {
    float cost[64]={0};
    int pos[64]={0}, prev[64], level[64], n=1, end=0;
    float best=5*lambda; // EOB
    for(int i=1;i<64;i++) {
        int j=zig[i];
        float x=fabsf(a[j]), step=q[j];
        if(x*2<=step || x*x<lambda*2) continue;
        int v=(int)(x/step+0.5f);
        float low=1e30f;
        // Also test the largest magnitude in the next cheaper category.
        for(int m=v;m;) {
            int bits=32-__builtin_clz(m);
            float d=m*step, error=d*(d-2*x);
            for(int k=n-1;k>=0;k--) {
                int run=i-pos[k]-1;
                int len=ac[(run%16)*16+bits][1];
                if(!len) continue;
                float score=cost[k]+error+lambda*(bits+len+(run/16)*ac[16][1]);
                if(score<low) {
                    low=score;
                    prev[n]=k;
                    level[n]=a[j]<0?-m:m;
                }
            }
            if(m!=v) break;
            m=(1<<(bits-1))-1;
        }
        if(low==1e30f) continue;
        pos[n]=i;
        cost[n]=low;
        float total=low+(i==63?0:5*lambda);
        if(total<best) { best=total; end=n; }
        n++;
    }
    int levels[64]={0};
    for(int k=end;k;k=prev[k]) levels[pos[k]]=level[k];
    if(above) refine(a,q,lambda*1.3f,ac,levels,dc_error,above,left);
    int last=0;
    for(int i=1;i<64;i++) {
        int j=zig[i];
        if(err) err[j]=levels[i]*q[j]-a[j];
        if(!levels[i]) continue;
        int run=i-last-1;
        while(run>=16) { symbol(w,ac,16); run-=16; }
        value(w,ac,run,levels[i]);
        last=i;
    }
    if(last!=63) put(w,31,5);
}

// A field is 14 strips (224 lines). The player starts RAINBOW 8 rasters
// lower than a full field, so 8 black lines stay above and below the picture
// and every byte goes to lines that show.
#define ROWS 14
#define BLOCKS (ROWS*96)

// rainbow_setup programs NULL to YUV (0,128,128). In this DCT a solid
// black Y block has DC -256. Bound each plane's RMS error to one level
// and reject visible detail even when the average is close to black.
static int black(const float a[][64]) {
    for(int k=0;k<6;k++) {
        float d=a[k][0]+(k<4?256:0);
        if(fabsf(d)>2) return 0;
        float energy=d*d;
        for(int j=1;j<64;j++) energy+=a[k][j]*a[k][j];
        if(energy>4) return 0;
    }
    return 1;
}

// DC is differential. Changing a rounded average also changes the cost of
// the following difference. Search three nearby levels per block, separately
// for each plane, between predictor resets.
static int averages(const float a[][64], int tiles, int c, int step,
                     float lambda, int *levels) {
    const int (*huff)[2]=c?HUFF_DC_UV:HUFF_DC_Y;
    int index[64], parent[64][3], n=0, last=0;
    // Only the zero predictor is reachable before the first block.
    float cost[3]={1e30f,0,1e30f};
    for(int b=0;b<tiles*6;b++) {
        if((b%6<4?0:b%6-3)!=c) continue;
        int center=lrintf(a[b][0]/step);
        float next[3];
        for(int i=0;i<3;i++) {
            int v=center+i-1;
            float error=v*step-a[b][0];
            next[i]=1e30f;
            for(int j=0;j<3;j++) {
                int diff=abs(v-(last+j-1));
                int bits=diff?32-__builtin_clz(diff):0;
                if(!huff[bits][1]) continue;
                float score=cost[j]+error*error+lambda*(bits+huff[bits][1]);
                if(score<next[i]) {
                    next[i]=score;
                    parent[n][i]=j;
                }
            }
        }
        memcpy(cost,next,sizeof cost);
        index[n++]=b;
        levels[b]=last=center;
    }
    int i=1;
    if(cost[0]<cost[i]) i=0;
    if(cost[2]<cost[i]) i=2;
    if(cost[i]>=1e30f) return 0;
    while(n) {
        n--;
        levels[index[n]]+=i-1;
        i=parent[n][i];
    }
    return 1;
}

static int trial(const float coeff[][64], uint8_t *out, int budget, float strength,
                 float err[][64], int quality) {
    Edges above[3][32]={0};
    uint8_t table[2][64];
    const float lambda[2]={strength*strength*.24f,strength*strength*.46f};
    for(int c=0;c<2;c++) for(int j=1;j<64;j++) {
        float x=j%8,y=j/8;
        float step=strength*(c?1.35f:1.f)*(1.4f+0.003f*(x*x+y*y));
        table[c][j]=fminf(254,fmaxf(1,roundf(step)));
    }
    table[0][0]=fminf(10,fmaxf(1,roundf(strength*.85f)));
    // Scale 4 leaves Y unchanged but the decoder divides UV DC by four.
    table[1][0]=4*fminf(10,fmaxf(2,roundf(strength)));
    Writer w={0,0,0,out};
    for(int row=0;row<ROWS;row++) {
        Edges left[4]={0};
        int dc[3]={0}, start=w.pos;
        w.pos+=4;
        if(!row) {
            memcpy(out+w.pos,table,128);
            w.pos+=128;
            symbol(&w,HUFF_DC_Y,20);
        }
        int levels[96], next=row*96;
        for(int b=row*96;b<(row+1)*96;b++) {
            if(b>=next && black(coeff+b)) {
                int run=1;
                while(b+6*run<(row+1)*96 && black(coeff+b+6*run)) run++;
                symbol(&w,HUFF_DC_Y,15);
                value(&w,HUFF_AC_Y,run-1,1);
                memset(dc,0,sizeof dc);
                if(err) for(int k=b;k<b+6*run;k++) {
                    for(int j=0;j<64;j++) err[k][j]=-coeff[k][j];
                    if(k%6<4) err[k][0]-=256;
                }
                if(quality) {
                    int col=b%96/6;
                    memset(left,0,sizeof left);
                    memset(above[0]+2*col,0,2*run*sizeof(Edges));
                    memset(above[1]+col,0,run*sizeof(Edges));
                    memset(above[2]+col,0,run*sizeof(Edges));
                }
                b+=6*run-1;
                continue;
            }
            if(b>=next) {
                next=b+6;
                while(next<(row+1)*96 && !black(coeff+next)) next+=6;
                for(int p=0;p<3;p++)
                    if(!averages(coeff+b,(next-b)/6,p,p?table[1][0]/4:table[0][0],
                             lambda[!!p],levels+b%96)) return 0;
            }
            int c=b%6<4?0:b%6-3;
            int dq=c?table[1][0]/4:table[0][0], v=levels[b%96];
            if(!value(&w,c?HUFF_DC_UV:HUFF_DC_Y,0,v-dc[c])) return 0;
            dc[c]=v;
            if(err) err[b][0]=v*dq-coeff[b][0];
            int x=c?b%96/6:2*(b%96/6)+b%6/2;
            int y=c?c+1:b%2;
            block(&w,coeff[b],table[!!c],lambda[!!c],
                  c?HUFF_AC_UV:HUFF_AC_Y,err?err[b]:0,v*dq-coeff[b][0],
                  quality?&above[c][x]:NULL,&left[y]);
            if(w.pos-start>2048 || w.pos>budget) return 0;
        }
        if(w.count) put(&w,0,8-w.count);
        if(w.pos&1) out[w.pos++]=0;
        memset(out+w.pos,0,8);
        w.pos+=8;
        int len=w.pos-start-10;
        if(w.pos-start>2048 || w.pos>budget) return 0;
        out[start]=255; out[start+1]=row?248:255;
        out[start+2]=len>>8; out[start+3]=len;
    }
    return w.pos;
}
// The DCT of one planar 4:2:0 field (Y 256x224, then U and V 128x112).
void transform(const uint8_t *src, float coeff[][64]) {
    for (int b=0;b<BLOCKS;b++) {
        int p=b%6, x=b/6%16, y=b/96, pitch=p<4?256:128;
        int offset=p<4 ? (16*y+8*(p%2))*256+16*x+8*(p/2)
                         : 4096*ROWS+(p-4)*1024*ROWS+8*y*128+8*x;
        float tmp[8][8];
        for(int i=0;i<8;i++) for(int j=0;j<8;j++) {
            float sum=0;
            for(int k=0;k<8;k++) sum+=basis[j][k]*(src[offset+i*pitch+k]-128);
            tmp[i][j]=sum;
        }
        for(int i=0;i<8;i++) for(int j=0;j<8;j++) {
            float sum=0;
            for(int k=0;k<8;k++) sum+=basis[i][k]*tmp[k][j];
            coeff[b][i*8+j]=sum;
        }
    }
}

// One field at one strength: its stream length, 0 when a strip exceeds the
// 2 KB the HuC6271 decodes in its 16 rasters. err (optional) receives the
// coding error of every coefficient.
int code(const float coeff[][64], uint8_t *out, float strength, float err[][64]) {
    return trial(coeff,out,32768,strength,err,0);
}

int code_quality(const float coeff[][64], uint8_t *out, float strength, float err[][64]) {
    return trial(coeff,out,32768,strength,err,1);
}
