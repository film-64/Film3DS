#include "raw_darkroom.h"
#include "color_encoding.h"
#include "film_runtime_contract.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool shape(unsigned w,unsigned h)
{ return w>=4 && h>=4 && !(w&1) && !(h&1) && (size_t)w<=FILM_RAW_MAX_PIXELS/h; }
static bool range(float x,float lo,float hi) { return isfinite(x) && x>=lo && x<=hi; }
static bool overlap(const void *a,size_t an,const void *b,size_t bn)
{uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;if(an>UINTPTR_MAX-x||bn>UINTPTR_MAX-y)return true;return an&&bn&&x<y+bn&&y<x+an;}
static unsigned color(FilmCfa cfa,unsigned x,unsigned y)
{
    static const unsigned colors[4][4]={{0,1,1,2},{2,1,1,0},{1,0,2,1},{1,2,0,1}};
    return colors[cfa][(y&1)*2+(x&1)];
}
static unsigned reflect(int x,unsigned n)
{ return x<0?(unsigned)-x:(unsigned)x>=n?2*n-2-(unsigned)x:(unsigned)x; }

FilmRawIsp film_raw_isp_default(void)
{ return (FilmRawIsp){.cfa=FILM_RGGB,.white=1023,.local_limit_ev=2,.wb={1,1,1},.ccm={1,0,0,0,1,0,0,0,1}}; }

FilmStatus film_raw_ccm_trial(FilmRawIsp *out)
{
    if (!out) return FILM_INVALID;
    /* Preserve neutral RGB. No per-shot AWB or additional tone encoding. */
    static const int words[9]=FILM_BATCH20_ARM1;
    FilmRawIsp isp=film_raw_isp_default();
    for (unsigned i=0;i<9;i+=3) {
        int sum=words[i]+words[i+1]+words[i+2];
        if (sum<=0) return FILM_INVALID;
        for (unsigned j=i;j<i+3;j++) isp.ccm[j]=(float)words[j]/sum;
    }
    *out=isp;
    return FILM_OK;
}

FilmStatus film_raw10_unpack(const uint8_t *wire,size_t bytes,
    unsigned w,unsigned h,uint16_t *samples,size_t capacity)
{
    if (!wire || !samples || !shape(w,h)) return FILM_INVALID;
    size_t n=(size_t)w*h;
    if (bytes!=2*n || capacity<n) return FILM_INVALID;
    uintptr_t a=(uintptr_t)wire,b=(uintptr_t)samples;
    if (a>UINTPTR_MAX-bytes || b>UINTPTR_MAX-2*n || (a<b+2*n && b<a+bytes)) return FILM_INVALID;
    for (size_t i=0;i<n;++i) if (wire[2*i+1]>3) return FILM_CORRUPT;
    for (size_t i=0;i<n;++i) samples[i]=(uint16_t)(((uint16_t)wire[2*i]<<2)|wire[2*i+1]);
    return FILM_OK;
}

static float median(float *v,unsigned n)
{
    for (unsigned i=1;i<n;++i) { float t=v[i];unsigned j=i;while(j && v[j-1]>t) {v[j]=v[j-1];--j;}v[j]=t; }
    return n&1?v[n/2]:(v[n/2-1]+v[n/2])*.5f;
}

/* The immediate samples on each axis are in a different Bayer phase from
 * the center. Compare each with its same-phase references across the axis.
 * Real detail can extend into one reference, so accept a contrast on either side. */
static bool supports_detail_on_axis(const uint16_t *center, ptrdiff_t along, ptrdiff_t across,
                                    float direction, float threshold)
{
    for (int side = -1; side <= 1; side += 2) {
        const uint16_t *near = center + side * along;
        if (direction * (*near - near[-2 * across]) >= threshold ||
            direction * (*near - near[ 2 * across]) >= threshold) return true;
    }
    return false;
}

/* An exact zero can be a dropped sample even if a textured neighborhood
 * fails the normal contrast gate. Require signal in the surrounding phases
 * and enough same-phase support to distinguish dark scene detail. */
static uint16_t zero_dropout_replacement(const uint16_t *raw, unsigned w, unsigned h, unsigned x, unsigned y)
{
    size_t pos = (size_t)y*w+x;
    const unsigned floor = FILM_RAW_ZERO_DROPOUT_FLOOR;
    if ((x && raw[pos-1] < floor) || (x+1 < w && raw[pos+1] < floor) ||
        (y && raw[pos-w] < floor) || (y+1 < h && raw[pos+w] < floor)) return 0;

    uint16_t grid[9] = {0};
    float neighbors[8];
    unsigned count = 0, zero_neighbors = 0;
    for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
        int yy = (int)y+2*dy, xx = (int)x+2*dx;
        if ((!dx && !dy) || xx < 0 || yy < 0 || (unsigned)xx >= w || (unsigned)yy >= h) continue;
        uint16_t value = raw[(size_t)yy*w+(unsigned)xx];
        if (!value) { ++zero_neighbors; continue; }
        if (value < floor) return 0;
        grid[3*(dy+1)+dx+1] = value;
        neighbors[count++] = value;
    }
    if (count < FILM_RAW_ZERO_DROPOUT_MIN_SUPPORT || zero_neighbors > FILM_RAW_ZERO_DROPOUT_MAX_ZERO_NEIGHBORS)
        return 0;

    int best_gradient = FILM_RAW_BAD_PIXEL_RANGE + 1;
    uint16_t replacement = 0;
    for (unsigned i = 0; i < 4; ++i) {
        uint16_t a = grid[i], b = grid[8-i];
        if (!a || !b) continue;
        int gradient = abs(a-b);
        if (gradient < best_gradient) {
            best_gradient = gradient;
            replacement = (uint16_t)((a+b+1)/2);
        }
    }
    return replacement ? replacement : (uint16_t)lroundf(median(neighbors,count));
}

FilmStatus film_raw_bad_pixel_clean(uint16_t *samples,unsigned w,unsigned h)
{
    if(!samples||!shape(w,h))return FILM_INVALID;
    size_t count=(size_t)w*h;
    for(size_t i=0;i<count;++i)if(samples[i]>1023)return FILM_CORRUPT;
    uint16_t *original=malloc(count*sizeof *original);if(!original)return FILM_NOMEM;
    memcpy(original,samples,count*sizeof *original);
    const ptrdiff_t row = w;
    for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) {
        size_t pos = (size_t)y * w + x;
        const uint16_t *center = original + pos;
        if (!*center) {
            uint16_t replacement = zero_dropout_replacement(original,w,h,x,y);
            if (replacement) { samples[pos] = replacement; continue; }
        }
        if (x < 2 || x + 2 >= w || y < 2 || y + 2 >= h) continue;
        float neighbors[8] = {
            center[-2*row-2], center[-2*row], center[-2*row+2], center[-2],
            center[2], center[2*row-2], center[2*row], center[2*row+2]
        };
        float sorted[8];
        memcpy(sorted, neighbors, sizeof sorted);
        float direction = *center > median(sorted, 8) ? 1.f : -1.f;
        unsigned first = 0, last = 7;
        while (sorted[last] - sorted[first] > FILM_RAW_BAD_PIXEL_RANGE &&
               last - first + 1 > FILM_RAW_BAD_PIXEL_MIN_SUPPORT) {
            if (direction > 0) --last;
            else ++first;
        }
        float span = sorted[last] - sorted[first];
        if (span > FILM_RAW_BAD_PIXEL_RANGE) continue;
        float background = (sorted[(first+last)/2] + sorted[(first+last+1)/2]) * .5f;
        float threshold = FILM_RAW_BAD_PIXEL_DIFFERENCE;
        if (background <= FILM_RAW_BAD_PIXEL_DARK_MAX && span <= FILM_RAW_BAD_PIXEL_DARK_RANGE)
            threshold = FILM_RAW_BAD_PIXEL_DARK_DIFFERENCE;
        if (direction * (*center - background) < threshold ||
            (first && background - sorted[first-1] < threshold) ||
            (last < 7 && sorted[last+1] - background < threshold)) continue;

        /* An opposing pair can be a narrow line through the candidate. */
        bool line = false;
        for (unsigned i = 0; i < 4; ++i) {
            if (direction * (neighbors[i] - background) >= threshold &&
                direction * (neighbors[7-i] - background) >= threshold) {
                line = true;
                break;
            }
        }
        if (line || (supports_detail_on_axis(center, 1, row, direction, threshold / 2) &&
                     supports_detail_on_axis(center, row, 1, direction, threshold / 2))) continue;
        samples[pos] = (uint16_t)lroundf(background);
    }
    free(original);return FILM_OK;
}

typedef struct { float green, gradient; } GreenEstimate;

static GreenEstimate green_axis(float center, float near_a, float near_b, float far_a, float far_b)
{
    float curvature = 2*center - far_a - far_b;
    float estimate = (near_a + near_b)*.5f + curvature*.25f;
    return (GreenEstimate){fmaxf(fminf(near_a, near_b), fminf(fmaxf(near_a, near_b), estimate)),
                           fabsf(near_a - near_b) + fabsf(curvature)};
}

/* A near-neutral two-level edge crossing both axes can make both green
 * interpolators blend across a diagonal. Only snap to the measured side
 * when the green samples and the farther same-CFA samples on BOTH axes
 * independently agree with that two-level model. Color edges and general
 * textures keep the original directional estimator. */
static bool neutral_diagonal_green(float center, float left, float right, float up, float down,
                                   float left2, float right2, float up2, float down2, float *out)
{
    const float contrast_min = .12f, plateau_delta = .012f;
    if (fabsf(left-right)<contrast_min || fabsf(up-down)<contrast_min) return false;
    bool same_left = fabsf(center-left)<fabsf(center-right);
    bool same_up = fabsf(center-up)<fabsf(center-down);
    float close_h = same_left ? left : right, far_h = same_left ? right : left;
    float close_v = same_up ? up : down, far_v = same_up ? down : up;
    if (fabsf(center-close_h)>plateau_delta || fabsf(center-close_v)>plateau_delta ||
        fabsf(far_h-far_v)>plateau_delta ||
        fabsf(left2-left)>plateau_delta || fabsf(right2-right)>plateau_delta ||
        fabsf(up2-up)>plateau_delta || fabsf(down2-down)>plateau_delta) return false;
    *out=(close_h+close_v)*.5f;
    return true;
}

/* Interpolate chroma instead of brightness. Neighbors with similar green
 * contribute more so a brightness edge is less likely to become a color edge. */
static float interpolate_chroma(const float *raw, const FilmRgb *rgb, float green,
                                const size_t *neighbors, unsigned count)
{
    float sum = 0, weights = 0;
    for (unsigned i = 0; i < count; ++i) {
        size_t n = neighbors[i];
        float weight = 1 / (FILM_RAW_DEMOSAIC_GREEN_WEIGHT_OFFSET + fabsf(rgb[n].g - green));
        sum += (raw[n] - rgb[n].g) * weight;
        weights += weight;
    }
    return fmaxf(0, green + sum / weights);
}

static void demosaic(const float *raw, FilmRgb *rgb, unsigned w, unsigned h, FilmCfa cfa)
{
    for (unsigned y = 0; y < h; ++y) {
        size_t row = (size_t)y*w;
        size_t up = (size_t)reflect((int)y-1,h)*w, down = (size_t)reflect((int)y+1,h)*w;
        size_t up2 = (size_t)reflect((int)y-2,h)*w, down2 = (size_t)reflect((int)y+2,h)*w;
        for (unsigned x = 0; x < w; ++x) {
            size_t i = row+x;
            rgb[i].g = raw[i];
            if (color(cfa,x,y) == 1) continue;
            float left=raw[row+reflect((int)x-1,w)], right=raw[row+reflect((int)x+1,w)];
            float upper=raw[up+x], lower=raw[down+x];
            float left2=raw[row+reflect((int)x-2,w)], right2=raw[row+reflect((int)x+2,w)];
            float upper2=raw[up2+x], lower2=raw[down2+x];
            if (neutral_diagonal_green(raw[i],left,right,upper,lower,left2,right2,upper2,lower2,&rgb[i].g))
                continue;
            GreenEstimate horizontal=green_axis(raw[i],left,right,left2,right2);
            GreenEstimate vertical=green_axis(raw[i],upper,lower,upper2,lower2);
            if (horizontal.gradient < vertical.gradient) rgb[i].g = horizontal.green;
            else if (vertical.gradient < horizontal.gradient) rgb[i].g = vertical.green;
            else rgb[i].g = (horizontal.green + vertical.green)*.5f;
        }
    }

    for (unsigned y = 0; y < h; ++y) {
        size_t row = (size_t)y*w;
        size_t up = (size_t)reflect((int)y-1,h)*w, down = (size_t)reflect((int)y+1,h)*w;
        for (unsigned x = 0; x < w; ++x) {
            size_t i = row+x;
            unsigned left = reflect((int)x-1,w), right = reflect((int)x+1,w);
            unsigned measured = color(cfa,x,y);
            float green = rgb[i].g;
            if (measured == 1) {
                const size_t horizontal[] = {row+left, row+right};
                const size_t vertical[] = {up+x, down+x};
                float horizontal_color = interpolate_chroma(raw,rgb,green,horizontal,2);
                float vertical_color = interpolate_chroma(raw,rgb,green,vertical,2);
                bool horizontal_is_red = color(cfa,x^1u,y) == 0;
                rgb[i].r = horizontal_is_red ? horizontal_color : vertical_color;
                rgb[i].b = horizontal_is_red ? vertical_color : horizontal_color;
            } else {
                const size_t diagonal[] = {up+left, up+right, down+left, down+right};
                float missing = interpolate_chroma(raw,rgb,green,diagonal,4);
                rgb[i].r = measured == 0 ? raw[i] : missing;
                rgb[i].b = measured == 2 ? raw[i] : missing;
            }
        }
    }
}

static int clipped_channel(FilmRgb p)
{
    float a[3]={p.r,p.g,p.b};
    int clipped=-1;
    for(int c=0;c<3;c++)if(a[c]>=.995f){
        if(clipped!=-1)return -1;
        clipped=c;
    }
    return clipped;
}

/* Local, conservative single-channel estimate in the sensor domain. Require
 * nearby, unclipped color ratios to agree. No all-channel inference and no
 * iterative propagation; work is the existing Bayer allocation, now scratch. */
static void recover_single_channel(FilmRgb *rgb,float *work,unsigned w,unsigned h)
{
    for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){
        size_t i=(size_t)y*w+x;
        int target=clipped_channel(rgb[i]);
        work[i]=0;
        if(target<0)continue;
        FilmRgb p=rgb[i];
        float a[3]={p.r,p.g,p.b};
        int g0=(target+1)%3,g1=(target+2)%3,guide=a[g0]>a[g1]?g0:g1;
        if(a[guide]<.20f||a[guide]>=.94f||a[target]>1.01f)continue;
        float sum=0,lo=INFINITY,hi=0;
        unsigned count=0;
        for(int dy=-3;dy<=3;dy++)for(int dx=-3;dx<=3;dx++){
            int xx=(int)x+dx,yy=(int)y+dy;
            if(xx<0||yy<0||(unsigned)xx>=w||(unsigned)yy>=h)continue;
            FilmRgb q=rgb[(size_t)yy*w+(unsigned)xx];
            float b[3]={q.r,q.g,q.b};
            if(b[target]<.60f||b[target]>=.965f||b[guide]<.2f||b[guide]>.94f||
               fabsf(b[guide]-a[guide])>.18f||clipped_channel(q)>=0)continue;
            float ratio=b[target]/b[guide];
            sum+=ratio;lo=fminf(lo,ratio);hi=fmaxf(hi,ratio);count++;
        }
        if(count<4||hi>lo*1.18f)continue;
        float estimate=fminf(1.5f,a[guide]*(sum/count));
        if(estimate>a[target]+.005f)work[i]=estimate;
    }
    for(size_t i=0;i<(size_t)w*h;i++)if(work[i]>0){
        switch(clipped_channel(rgb[i])){
        case 0:rgb[i].r=work[i];break;
        case 1:rgb[i].g=work[i];break;
        case 2:rgb[i].b=work[i];break;
        }
    }
}

/* Legacy prepared display clips negative values; scene grading does not. */
static float encode_display(float v)
{ return film_srgb_encode_component(fmaxf(v,0)); }

typedef struct { unsigned low,high; float fraction; } LocalAxis;

static LocalAxis local_axis(unsigned index,unsigned cells)
{
    float p=fminf(fmaxf(((float)index-15.5f)/32,0),cells-1);
    unsigned low=(unsigned)p;
    return (LocalAxis){low,low+1<cells?low+1:low,p-low};
}

static void local_row(float *out,unsigned width,const float *grid,unsigned cells)
{
    for(unsigned x=0;x<width;++x){
        LocalAxis a=local_axis(x,cells);
        out[x]=(1-a.fraction)*grid[a.low]+a.fraction*grid[a.high];
    }
}

/* Spatial base is computed on a small log-luminance grid. Bilateral range
 * weights avoid spreading exposure across strong scene edges. A shared gain
 * preserves RGB ratios; the EV bound prevents unbounded shadow amplification.
 * This adjusts rendering only: it cannot recover saturated sensor samples. */
static FilmStatus local_exposure(FilmRgb *rgb,unsigned w,unsigned h,const FilmRawIsp *p)
{
    if (!p->local_strength || !p->local_limit_ev) return FILM_OK;
    unsigned gw=(w+31)/32,gh=(h+31)/32;
    float *grid=calloc((size_t)gw*gh,sizeof *grid),*gains=malloc((size_t)gw*gh*sizeof *gains);
    if (!grid || !gains) {free(grid);free(gains);return FILM_NOMEM;}
    for(unsigned by=0;by<gh;++by)for(unsigned bx=0;bx<gw;++bx){
        float sum=0;unsigned count=0;
        for(unsigned y=by*32;y<h && y<(by+1)*32;++y)for(unsigned x=bx*32;x<w && x<(bx+1)*32;++x){
            FilmRgb a=rgb[(size_t)y*w+x];
            sum+=log2f(fmaxf(.2126f*a.r+.7152f*a.g+.0722f*a.b,1e-6f));++count;
        }
        grid[by*gw+bx]=sum/count;
    }
    for(unsigned y=0;y<gh;++y)for(unsigned x=0;x<gw;++x){
        float sum=0,weight=0,center=grid[y*gw+x];
        for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx){
            int xx=(int)x+dx,yy=(int)y+dy;if(xx<0||yy<0||xx>=(int)gw||yy>=(int)gh)continue;
            float a=grid[yy*gw+xx],d=a-center;
            float k=expf(-.25f*(dx*dx+dy*dy)-.5f*d*d);
            sum+=a*k;weight+=k;
        }
        float ev=p->local_strength*(log2f(.18f)-sum/weight);
        gains[y*gw+x]=fminf(fmaxf(ev,-p->local_limit_ev),p->local_limit_ev);
    }
    /* Two horizontal scanlines, not an image-sized table. Holding them
     * across a 32-row grid band avoids repeating the same horizontal lerps.
     * Very wide images or low-memory callers still get the same math. */
    float *rows=w<=2048?malloc(2*(size_t)w*sizeof *rows):NULL;
    float *top=rows,*bottom=rows?rows+w:NULL;
    unsigned prev_top=gh,prev_bottom=gh;
    for(unsigned y=0;y<h;++y){
        LocalAxis by=local_axis(y,gh);
        const float *low=gains+(size_t)by.low*gw,*high=gains+(size_t)by.high*gw;
        if(rows){
            if(by.low!=prev_top){
                if(by.low==prev_bottom){
                    float *swap=top;top=bottom;bottom=swap;
                    prev_bottom=prev_top;
                }else local_row(top,w,low,gw);
                prev_top=by.low;
            }
            if(by.high!=by.low&&by.high!=prev_bottom){
                local_row(bottom,w,high,gw);
                prev_bottom=by.high;
            }
        }
        for(unsigned x=0;x<w;++x){
            float lo,hi;
            if(rows){
                lo=top[x];
                hi=by.low==by.high?lo:bottom[x];
            }else{
                LocalAxis a=local_axis(x,gw);
                lo=(1-a.fraction)*low[a.low]+a.fraction*low[a.high];
                hi=(1-a.fraction)*high[a.low]+a.fraction*high[a.high];
            }
            /* Retain both terms even at the edges: identical operation order. */
            float ev=(1-by.fraction)*lo+by.fraction*hi;
            float gain=exp2f(ev);FilmRgb *a=&rgb[(size_t)y*w+x];a->r*=gain;a->g*=gain;a->b*=gain;
        }
    }
    free(rows);free(grid);free(gains);return FILM_OK;
}

bool film_raw_noise_supported(unsigned gr,unsigned gb)
{
    return gr==gb && gr>=544 && gr<=566;
}

/* F/I natural frames: variance in DN^2 = slope * (gain / 40) * DN.
 * Compare complete 2x2 cells. Shared weights keep an edge in any phase
 * from spreading into its neighbors. The uninitialized RGB allocation
 * supplies variance, residual sums and weights until demosaicing starts. */
static void denoise_bayer(float *raw,unsigned w,unsigned h,const FilmRawIsp *p,float *scratch)
{
    static const float slopes[4]=FILM_RAW_NOISE_SLOPES;
    const unsigned offset[4]={0,1,w,w+1};
    float gain=(p->green_core[0]-512)/40.f;
    size_t n=(size_t)w*h;
    float *var=scratch+n,*weights=var+n;
    memset(scratch,0,n*sizeof *scratch);
    for(size_t i=0;i<n/4;i++)weights[i]=1;
    for(unsigned k=0;k<4;k++){
        float span=p->white-p->black[k];
        float scale=slopes[k]*gain/(span*span);
        for(unsigned y=0;y<h;y+=2)for(unsigned x=0;x<w;x+=2){
            size_t i=(size_t)y*w+x+offset[k];
            var[i]=scale*(raw[i]*span+p->black[k]);
        }
    }
    for(unsigned y=0;y<h;y+=2)for(unsigned x=0;x<w;x+=2){
        size_t i=(size_t)y*w+x;
        size_t cell=(size_t)(y/2)*(w/2)+x/2;
        float *sum=scratch+4*cell;
        /* Earlier cells have already contributed in raster order. Visit
         * right and the next row once, adding opposite residuals. No
         * subsequent pair reads this cell, so finalize it in place. */
        for(unsigned dy=0;dy<=2;dy+=2)for(int dx=dy?-2:2;dx<=2;dx+=2){
            int xx=(int)x+dx;
            if(xx<0||xx>=(int)w||y+dy>=h)continue;
            size_t j=(size_t)(y+dy)*w+xx;
            size_t other=cell+(dy?w/2:0)+dx/2;
            float d[4],energy=0,variance=0;
            bool clipped=false;
            for(unsigned k=0;k<4;k++){
                size_t a=i+offset[k],b=j+offset[k];
                if(raw[a]>=1||raw[b]>=1){clipped=true;break;}
                d[k]=raw[b]-raw[a];
                energy+=d[k]*d[k];
                variance+=var[a]+var[b];
            }
            if(clipped||variance<=0||energy>=4*variance)continue;
            float weight=1-energy/(4*variance);
            weight*=weight;
            weights[cell]+=weight;
            weights[other]+=weight;
            for(unsigned k=0;k<4;k++){
                float delta=weight*d[k];
                sum[k]+=delta;
                scratch[4*other+k]-=delta;
            }
        }
        /* Shrink common luminance less than the colour residual. */
        float luma=.2126f*sum[0]+.3576f*(sum[1]+sum[2])+.0722f*sum[3];
        float amount=p->raw_denoise/weights[cell];
        for(unsigned k=0;k<4;k++){
            size_t a=i+offset[k];
            raw[a]=fmaxf(0,raw[a]+amount*(sum[k]-.5f*luma));
        }
    }
}

/* Exactly one typed output is supplied by the two public entry points. */
static FilmStatus prepare(const FilmRaw10View *raw, const FilmRawIsp *p,
                          FilmRawScene *scene, FilmRawPrepared *display)
{
    const void *out = scene ? (const void *)scene : (const void *)display;
    size_t size = scene ? sizeof *scene : sizeof *display;
    if (!raw || !raw->samples || !p || !out || !shape(raw->width,raw->height) ||
        (unsigned)p->cfa>FILM_GBRG || !range(p->white,1,1023) || !range(p->exposure_ev,-8,8) ||
        !range(p->shoulder,0,.99f) || !range(p->local_strength,0,1) || !range(p->local_limit_ev,0,4) ||
        p->bad_pixel_count>FILM_RAW_MAX_BAD_PIXELS || (p->bad_pixel_count && !p->bad_pixels)) return FILM_INVALID;
    if(!range(p->raw_denoise,0,1))return FILM_INVALID;
    if(p->raw_denoise>0&&(p->cfa!=FILM_RGGB||!film_raw_noise_supported(p->green_core[0],p->green_core[1])))return FILM_UNSUPPORTED;
    for (unsigned i=0;i<4;++i) if (!range(p->black[i],0,p->white-1)) return FILM_INVALID;
    for (unsigned i=0;i<3;++i) if (!range(p->wb[i],.125f,8) || !range(p->ccm_offset[i],-1,1)) return FILM_INVALID;
    for (unsigned i=0;i<9;++i) if (!range(p->ccm[i],-8,8)) return FILM_INVALID;
    bool shading=false;
    for(unsigned c=0;c<3;++c)for(unsigned i=0;i<6;++i){
        if(!range(p->lens_shading[c][i],-4,4))return FILM_INVALID;
        if(p->lens_shading[c][i])shading=true;
    }
    unsigned w=raw->width,h=raw->height;size_t n=(size_t)w*h;
    if(overlap(out,size,raw->samples,n*sizeof *raw->samples)||overlap(out,size,p,sizeof *p)||
       overlap(out,size,raw,sizeof *raw)||overlap(out,size,p->bad_pixels,p->bad_pixel_count*sizeof *p->bad_pixels))return FILM_INVALID;
    if (scene ? scene->pixels : display->pixels) return FILM_INVALID;
    for (size_t i=0;i<n;++i) if (raw->samples[i]>1023) return FILM_CORRUPT;
    uint8_t *mask=p->bad_pixel_count?calloc(n,1):NULL;
    if (p->bad_pixel_count && !mask) return FILM_NOMEM;
    for (unsigned i=0;i<p->bad_pixel_count;++i) {
        unsigned x=p->bad_pixels[i].x,y=p->bad_pixels[i].y;
        if (x>=w || y>=h || mask[(size_t)y*w+x]) {free(mask);return FILM_INVALID;}
        mask[(size_t)y*w+x]=1;
    }
    float *work=malloc(n*sizeof *work);
    FilmRgb *rgb=malloc(n*sizeof *rgb);
    if (!work || !rgb) {free(mask);free(work);free(rgb);return FILM_NOMEM;}
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned phase=(y&1)*2+(x&1);size_t i=(size_t)y*w+x;
        float v=raw->samples[i];
        if (mask && mask[i]) {
            float values[8];unsigned count=0;
            for (int dy=-2;dy<=2;dy+=2) for (int dx=-2;dx<=2;dx+=2) {
                int xx=(int)x+dx,yy=(int)y+dy;
                if ((!dx && !dy) || xx<0 || yy<0 || xx>=(int)w || yy>=(int)h) continue;
                size_t j=(size_t)yy*w+(unsigned)xx;
                if (!mask[j]) values[count++]=raw->samples[j];
            }
            if (!count) {free(mask);free(work);free(rgb);return FILM_INVALID;}
            v=median(values,count);
        }
        work[i]=fmaxf(v-p->black[phase],0)/(p->white-p->black[phase]);
    }
    free(mask);
    if(p->raw_denoise>0)denoise_bayer(work,w,h,p,(float *)rgb);
    demosaic(work,rgb,w,h,p->cfa);
    if(p->recover_highlights)recover_single_channel(rgb,work,w,h);
    free(work);
    /* Sensor WB and exposure scale input columns. Spatial shading stays
     * per pixel, and the additive correction stays in output coordinates. */
    float exposure=exp2f(p->exposure_ev),matrix[9];
    bool identity=!shading;
    for(unsigned row=0;row<3;row++){
        if(p->ccm_offset[row]!=0)identity=false;
        for(unsigned col=0;col<3;col++){
            unsigned k=3*row+col;
            matrix[k]=p->ccm[k]*p->wb[col]*exposure;
            if(matrix[k]!=(row==col?1.f:0.f))identity=false;
        }
    }
    if(scene&&identity){*scene=(FilmRawScene){w,h,rgb};return FILM_OK;}
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        FilmRgb pixel = rgb[(size_t)y*w+x];
        float v[3] = {pixel.r,pixel.g,pixel.b};
        if(shading){
            float xx=2.f*x/(w-1)-1,yy=2.f*y/(h-1)-1;
            float basis[6]={1,xx,yy,xx*xx,xx*yy,yy*yy};
            for(unsigned c=0;c<3;++c){float ev=0;for(unsigned j=0;j<6;++j)ev+=p->lens_shading[c][j]*basis[j];
                v[c]*=exp2f(fminf(fmaxf(ev,-2),2));}
        }
        float a[3];
        for (unsigned c=0;c<3;++c) a[c]=matrix[3*c]*v[0]+matrix[3*c+1]*v[1]+matrix[3*c+2]*v[2]+p->ccm_offset[c];
        if(!scene)for(unsigned c=0;c<3;++c)a[c]=fmaxf(0,a[c]);
        rgb[(size_t)y*w+x]=(FilmRgb){a[0],a[1],a[2]};
    }
    if(scene){*scene=(FilmRawScene){w,h,rgb};return FILM_OK;}
    FilmStatus status=local_exposure(rgb,w,h,p);
    if(status!=FILM_OK){free(rgb);return status;}
    for(size_t i=0;i<n;++i){
        float a[3]={rgb[i].r,rgb[i].g,rgb[i].b};
        float peak=fmaxf(a[0],fmaxf(a[1],a[2])),gain=1;
        if (p->shoulder && peak>p->shoulder) {
            float k=p->shoulder;
            gain=(k+(1-k)*(1-expf(-(peak-k)/(1-k))))/peak;
        }
        rgb[i]=(FilmRgb){encode_display(a[0]*gain),encode_display(a[1]*gain),encode_display(a[2]*gain)};
    }
    *display=(FilmRawPrepared){w,h,rgb};return FILM_OK;
}

FilmStatus film_raw_isp_prepare(const FilmRaw10View *raw,const FilmRawIsp *p,FilmRawPrepared *out)
{
    return prepare(raw,p,NULL,out);
}
FilmStatus film_raw_scene_prepare(const FilmRaw10View *raw,const FilmRawIsp *p,FilmRawScene *out)
{
    return prepare(raw,p,out,NULL);
}
void film_raw_scene_free(FilmRawScene *p)
{if(p){free(p->pixels);*p=(FilmRawScene){0};}}
FilmStatus film_raw_scene_preview_half(const FilmRawScene *src,FilmRawScene *out)
{
    if(!src||!out||src==(const FilmRawScene *)out||out->pixels||!src->pixels||
       !src->width||!src->height||
       (size_t)src->width>FILM_RAW_MAX_PIXELS/src->height)return FILM_INVALID;
    unsigned w=(src->width+1)/2,h=(src->height+1)/2;
    FilmRgb *pixels=malloc((size_t)w*h*sizeof *pixels);
    if(!pixels)return FILM_NOMEM;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        FilmRgb sum={0};unsigned count=0;
        for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx){
            unsigned xx=x*2+dx,yy=y*2+dy;
            if(xx>=src->width||yy>=src->height)continue;
            FilmRgb v=src->pixels[(size_t)yy*src->width+xx];
            sum.r+=v.r;sum.g+=v.g;sum.b+=v.b;++count;
        }
        pixels[(size_t)y*w+x]=(FilmRgb){sum.r/count,sum.g/count,sum.b/count};
    }
    *out=(FilmRawScene){w,h,pixels};
    return FILM_OK;
}

/* Scene curve in stops relative to 18% gray. Positive segment slopes for all
 * legal controls: knots six stops apart, offsets at most +/-2.5 EV. */
static float scene_gain(float y,const FilmDevelopOptions *o)
{
    if(!o || (!o->raw_shadows&&!o->raw_midtones&&!o->raw_highlights))return 1;
    const FilmSceneCurve *curve=o->curve_cache;
    if(curve&&curve->ready&&curve->shadows==o->raw_shadows&&
       curve->midtones==o->raw_midtones&&curve->highlights==o->raw_highlights){
        if(y<=.18f/64)return curve->gains[0];
        if(y>=.18f*64)return curve->gains[12*FILM_CURVE_STEPS];
        int octave;
        float frac=frexpf(y/.18f,&octave)*2-1;
        float index=frac*FILM_CURVE_STEPS;
        unsigned k=(unsigned)index,base=(unsigned)(octave+5)*FILM_CURVE_STEPS+k;
        if(base<12*FILM_CURVE_STEPS)
            return curve->gains[base]+(index-k)*(curve->gains[base+1]-curve->gains[base]);
    }
    float x=log2f(fmaxf(y,1e-10f)/.18f),offset;
    if(x<=-6)offset=o->raw_shadows;
    else if(x<0)offset=o->raw_shadows+(o->raw_midtones-o->raw_shadows)*(x+6)/6;
    else if(x<6)offset=o->raw_midtones+(o->raw_highlights-o->raw_midtones)*x/6;
    else offset=o->raw_highlights;
    return exp2f(offset);
}

FilmStatus film_bake_scene_curve(FilmSceneCurve *out,float low,float mid,float high)
{
    if(!out)return FILM_INVALID;
    out->ready=false;
    if(!range(low,-2.5f,2.5f)||!range(mid,-2.5f,2.5f)||!range(high,-2.5f,2.5f))return FILM_INVALID;
    out->shadows=low;out->midtones=mid;out->highlights=high;
    FilmDevelopOptions opts={.raw_shadows=low,.raw_midtones=mid,.raw_highlights=high};
    for(int i=0;i<=12*FILM_CURVE_STEPS;i++){
        float y=ldexpf(.18f*(1+(float)(i%FILM_CURVE_STEPS)/FILM_CURVE_STEPS),i/FILM_CURVE_STEPS-6);
        out->gains[i]=scene_gain(y,&opts);
    }
    out->ready=true;
    return FILM_OK;
}

/* Only untagged display-domain looks and neutral output need a default
 * shoulder. Preserve the native range of log, custom domains and adapters. */
static bool display_domain(const FilmLut *lut,const FilmProfile *p)
{
    if (!lut || !p->strength) return true;
    FilmTransfer in=lut->has_transfer?lut->input:p->input;
    FilmTransfer out=lut->has_transfer?lut->output:p->output;
    return !lut->has_adapter && !lut->shadow_shaper && in==out &&
        (in==FILM_SRGB || in==FILM_LINEAR_SRGB) &&
        lut->min.r==0 && lut->min.g==0 && lut->min.b==0 &&
        lut->max.r==1 && lut->max.g==1 && lut->max.b==1;
}

static FilmStatus prepare_output_grade(const FilmLut *lut,const FilmRecipe *recipe,
    const FilmOutputBake *bake,FilmDevelopGrade *out)
{
    if (recipe->lut_id[0] && recipe->profile.strength && !lut) return FILM_STATE;
    if(lut&&!film_lut_geometry_valid(lut))return FILM_INVALID;
    *out=film_develop_grade_prepare_baked(lut,recipe,bake);
    return FILM_OK;
}

static bool grade_to_u16(FilmRgb q,FilmTransfer transfer,const FilmDevelopGrade *grade,uint16_t *pixels)
{
    if (!isfinite(q.r) || !isfinite(q.g) || !isfinite(q.b)) return false;
    q=transfer==FILM_LINEAR_SRGB?film_scene_grade_pixel(q,grade):film_develop_grade_pixel(q,grade);
    float v[3]={q.r,q.g,q.b};
    for (unsigned c=0;c<3;++c) {
        if (!isfinite(v[c])) return false;
        pixels[c]=(uint16_t)lroundf(fminf(fmaxf(v[c],0),1)*65535);
    }
    return true;
}

static FilmStatus grade_pixels(const FilmRgb *input,unsigned width,unsigned height,
    FilmTransfer transfer,const FilmDevelopGrade *grade,FilmDevelopCanvas *out)
{
    size_t n=(size_t)width*height;
    uint16_t *pixels=malloc(n*3*sizeof *pixels);
    if (!pixels) return FILM_NOMEM;
    for (size_t i=0;i<n;++i) {
        if(!grade_to_u16(input[i],transfer,grade,pixels+3*i)){free(pixels);return FILM_INVALID;}
    }
    *out=(FilmDevelopCanvas){width,height,pixels};
    return FILM_OK;
}

void film_raw_grade_scratch_free(FilmRawGradeScratch *scratch)
{
    if(scratch){free(scratch->pixels);*scratch=(FilmRawGradeScratch){0};}
}

static FilmRgb *acquire_grade_work(FilmRawGradeScratch *scratch,size_t n)
{
    if(!scratch)return malloc(n*sizeof(FilmRgb));
    if(scratch->capacity<n){
        /* Previous contents have no meaning; do not retain two frames on growth. */
        film_raw_grade_scratch_free(scratch);
        scratch->pixels=malloc(n*sizeof *scratch->pixels);
        if(scratch->pixels)scratch->capacity=n;
    }
    return scratch->pixels;
}

static FilmRgb apply_scene_adjustment(FilmRgb a,float wb[3][3],const FilmDevelopOptions *o)
{
    float b[3];
    for(unsigned c=0;c<3;c++)b[c]=wb[c][0]*a.r+wb[c][1]*a.g+wb[c][2]*a.b;
    float y=.2126f*b[0]+.7152f*b[1]+.0722f*b[2],gain=scene_gain(y,o);
    return (FilmRgb){b[0]*gain,b[1]*gain,b[2]*gain};
}

static FilmRgb apply_scene_shoulder(FilmRgb a,float knee,bool bounded)
{
    float peak=fmaxf(a.r,fmaxf(a.g,a.b)),gain=1;
    if(knee&&peak>knee)gain=(knee+(1-knee)*(1-expf(-(peak-knee)/(1-knee))))/peak;
    /* C1 at 0.8, positive slope above white. Scale together, do not clip axes. */
    if(bounded && peak>.8f)gain=(1.f-.04f/(peak-.6f))/peak;
    FilmRgb linear={a.r*gain,a.g*gain,a.b*gain};
    if(bounded && (linear.r<0 || linear.g<0 || linear.b<0))
        linear=film_fit_chroma(linear,.2126f*linear.r+.7152f*linear.g+.0722f*linear.b,1);
    return linear;
}

static FilmStatus grade_pointwise(const FilmRawScene *scene,float wb[3][3],const FilmDevelopOptions *o,
    float knee,bool bounded,const FilmDevelopGrade *grade,FilmDevelopCanvas *out)
{
    size_t n=(size_t)scene->width*scene->height;
    uint16_t *pixels=malloc(n*3*sizeof *pixels);
    if(!pixels)return FILM_NOMEM;
    for(size_t i=0;i<n;++i){
        FilmRgb a=scene->pixels[i];
        if(!isfinite(a.r)||!isfinite(a.g)||!isfinite(a.b)){free(pixels);return FILM_INVALID;}
        FilmRgb q=apply_scene_shoulder(apply_scene_adjustment(a,wb,o),knee,bounded);
        if(!grade_to_u16(q,FILM_LINEAR_SRGB,grade,pixels+3*i)){free(pixels);return FILM_INVALID;}
    }
    *out=(FilmDevelopCanvas){scene->width,scene->height,pixels};
    return FILM_OK;
}

FilmStatus film_raw_scene_grade(const FilmRawScene *scene,const FilmRecipe *recipe,
    const FilmLut *lut,const FilmDevelopOptions *o,FilmDevelopCanvas *out)
{
    if(!scene||!scene->pixels||!shape(scene->width,scene->height)||!out||film_recipe_validate(recipe)!=FILM_OK)return FILM_INVALID;
    size_t n=(size_t)scene->width*scene->height;
    if(out->pixels || overlap(out,sizeof *out,scene->pixels,n*sizeof(FilmRgb)) ||
       overlap(out,sizeof *out,scene,sizeof *scene)||overlap(out,sizeof *out,recipe,sizeof *recipe)||
       overlap(out,sizeof *out,o,o?sizeof *o:0))return FILM_INVALID;
    if(o&&(!range(o->raw_shadows,-2.5f,2.5f)||!range(o->raw_midtones,-2.5f,2.5f)||!range(o->raw_highlights,-2.5f,2.5f)||
       !range(o->raw_shoulder,0,.99f)||!range(o->raw_local,0,1)||!range(o->raw_local_limit,0,4)||
       !range(o->meter_ev,-4,4)||!range(o->chroma_denoise,0,1)))return FILM_INVALID;
    FilmRawGradeScratch *scratch=o?o->raw_grade_scratch:NULL;
    if(scratch && (overlap(scratch,sizeof *scratch,out,sizeof *out)||
       overlap(scratch,sizeof *scratch,scene->pixels,n*sizeof(FilmRgb))||
       overlap(scratch,sizeof *scratch,scene,sizeof *scene)||
       overlap(scratch,sizeof *scratch,o,sizeof *o)||overlap(scratch,sizeof *scratch,recipe,sizeof *recipe)||
       scratch->capacity>FILM_RAW_MAX_PIXELS||(!scratch->pixels!=!scratch->capacity)||
       overlap(scratch->pixels,scratch->capacity*sizeof(FilmRgb),scene->pixels,n*sizeof(FilmRgb))))
        return FILM_INVALID;
    float wb[3][3];
    FilmStatus status=FILM_OK;
    FilmWhiteBalance wanted=recipe->white_balance;
    const FilmCreativeWhite *cached=o?o->white_balance_cache:NULL;
    if(cached&&cached->ready&&cached->controls.kelvin==wanted.kelvin&&
       cached->controls.red==wanted.red&&cached->controls.blue==wanted.blue)
        memcpy(wb,cached->matrix,sizeof wb);
    else status=film_white_balance_matrix(wanted,wb);
    if(status!=FILM_OK)return status;
    float exposure=exp2f(recipe->input_tone.value[FILM_TONE_EV])*(o?exp2f(o->meter_ev):1);
    for(unsigned c=0;c<3;c++)for(unsigned j=0;j<3;j++)wb[c][j]*=exposure;
    FilmRecipe final=*recipe;final.white_balance=(FilmWhiteBalance){0};final.input_tone.value[FILM_TONE_EV]=0;final.base_saturation=0;
    FilmDevelopGrade grade;
    status=prepare_output_grade(lut,&final,o?o->output_bake:NULL,&grade);
    if(status!=FILM_OK)return status;
    float knee=film_lut_bypasses_raw_shoulder(lut,recipe)?0:(o?o->raw_shoulder:0);
    bool bounded=!knee && display_domain(lut,&recipe->profile);
    bool local=o&&o->raw_local&&o->raw_local_limit;
    bool halo=o&&o->halation, direct=!(o&&o->chroma_denoise);
    /* Independent pixels need no full-frame float buffer. Keep the separate
     * stages (and their original order) for any operation using neighbors. */
    if(!local&&!halo&&direct)
        return grade_pointwise(scene,wb,o,knee,bounded,&grade,out);

    FilmRgb *work=acquire_grade_work(scratch,n);
    if(!work)return FILM_NOMEM;
    for(size_t i=0;i<n;++i){
        FilmRgb a=scene->pixels[i];
        if(!isfinite(a.r)||!isfinite(a.g)||!isfinite(a.b)){status=FILM_INVALID;break;}
        work[i]=apply_scene_adjustment(a,wb,o);
    }
    if(status==FILM_OK&&local){
        FilmRawIsp settings=film_raw_isp_default();
        settings.local_strength=o->raw_local;settings.local_limit_ev=o->raw_local_limit;
        status=local_exposure(work,scene->width,scene->height,&settings);
    }
    if(status==FILM_OK&&halo)status=film_raw_scene_halation(work,scene->width,scene->height);
    for(size_t i=0;status==FILM_OK&&i<n;++i){
        FilmRgb linear=apply_scene_shoulder(work[i],knee,bounded);
        work[i]=direct?linear:film_color_encode_linear(linear,FILM_SRGB);
    }
    if(status==FILM_OK&&!direct)status=film_darkroom_denoise(work,scene->width,scene->height,o->chroma_denoise);
    if(status==FILM_OK)status=grade_pixels(work,scene->width,scene->height,
        direct?FILM_LINEAR_SRGB:FILM_SRGB,&grade,out);
    if(!scratch)free(work);
    return status;
}

void film_raw_prepared_free(FilmRawPrepared *p)
{ if(p) {free(p->pixels);*p=(FilmRawPrepared){0};} }

FilmStatus film_raw_grade_canvas(const FilmRawPrepared *p,
    const FilmRecipe *recipe,const FilmLut *lut,FilmDevelopCanvas *out)
{
    if (!p || !p->pixels || !shape(p->width,p->height) || !out || film_recipe_validate(recipe)!=FILM_OK) return FILM_INVALID;
    size_t n=(size_t)p->width*p->height;
    if(overlap(out,sizeof *out,p->pixels,n*sizeof *p->pixels)||overlap(out,sizeof *out,recipe,sizeof *recipe)||
       overlap(out,sizeof *out,p,sizeof *p))return FILM_INVALID;
    if(out->pixels)return FILM_INVALID;
    FilmDevelopGrade grade;
    FilmStatus status=prepare_output_grade(lut,recipe,NULL,&grade);
    return status==FILM_OK?grade_pixels(p->pixels,p->width,p->height,FILM_SRGB,&grade,out):status;
}
