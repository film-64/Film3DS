#include "raw_darkroom.h"
#include "film_runtime_contract.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t little(const uint8_t *b)
{
    return b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;
}

/* F3WB1 is bound to the same decoded payload as the roll cache. */
FilmStatus film_bound_isp(FILE *in,uint32_t crc,FilmRawIsp *out)
{
    if(!in||!out)return FILM_INVALID;
    uint8_t data[16];
    if(fread(data,1,sizeof data,in)!=sizeof data||fgetc(in)!=EOF||ferror(in)||
       memcmp(data,"F3WB1",5)||little(data+5)!=crc)return FILM_CORRUPT;
    uint32_t check=UINT32_MAX;
    for(unsigned i=0;i<12;i++){
        check^=data[i];
        for(unsigned bit=0;bit<8;bit++)check=(check>>1)^((check&1)?UINT32_C(0xedb88320):0);
    }
    if(~check!=little(data+12))return FILM_CORRUPT;
    if(!film_shot_wb_valid(data+9))return FILM_CORRUPT;
    FilmRawIsp isp;
    FilmStatus s=film_raw_ccm_trial("film-raw-ccm-trial/v1",&isp);
    if(s!=FILM_OK)return s;
    for(unsigned i=0;i<3;i++)isp.wb[i]=(float)data[9+i]/data[10];
    *out=isp;
    return FILM_OK;
}

FilmStatus film_shot_isp(const FilmFrame *frame,FilmRawIsp *out)
{
    if(!frame||!out)return FILM_INVALID;
    if(!film_shot_wb_valid(frame->shot_wb))return FILM_CORRUPT;
    FilmRawIsp isp=film_raw_isp_default();
    for(unsigned i=0;i<3;i++)isp.wb[i]=(float)frame->shot_wb[i]/frame->shot_wb[1];
    const int16_t *m=frame->shot_ccm;
    if(film_shot_ccm_present(m)){
        if(!film_shot_ccm_valid(m))return FILM_CORRUPT;
        for(unsigned i=0;i<9;i+=3){
            int sum=m[i]+m[i+1]+m[i+2];
            for(unsigned j=i;j<i+3;j++)isp.ccm[j]=(float)m[j]/sum;
        }
    }
    *out=isp;
    return FILM_OK;
}

static int compare(const void *a,const void *b)
{
    float x=*(const float *)a,y=*(const float *)b;
    return (x>y)-(x<y);
}

static bool valid(const FilmRawScene *s)
{
    return s&&s->pixels&&s->width>=4&&s->height>=4&&s->width<=FILM_RAW_MAX_PIXELS/s->height;
}

/* The median is exposure-equivariant. Exclude sensor black, keep highlights
 * in the population and reject frames with no usable midtone. */
FilmStatus film_scene_meter(const FilmRawScene *s,float *ev)
{
    if(!valid(s)||!ev)return FILM_INVALID;
    float values[256];
    unsigned n=0;
    for(unsigned i=0;i<256;i++){
        unsigned x=(2*(i%16)+1)*s->width/32,y=(2*(i/16)+1)*s->height/32;
        FilmRgb p=s->pixels[y*s->width+x];
        float v=.2126f*p.r+.7152f*p.g+.0722f*p.b;
        if(!isfinite(v))return FILM_CORRUPT;
        if(v>.002f)values[n++]=v;
    }
    if(n<32)return FILM_STATE;
    qsort(values,n,sizeof(float),compare);
    float mid=.5f*(values[(n-1)/2]+values[n/2]);
    if(mid>=.98f)return FILM_STATE;
    *ev=fmaxf(-4,fminf(4,log2f(.18f/mid)));
    return FILM_OK;
}

/* Explicit estimate only. Reject strongly coloured patches, near black
 * and saturation. Apply WB before the row-normalized trial CCM. */
FilmStatus film_scene_auto_balance(FilmRawScene *s)
{
    if(!valid(s))return FILM_INVALID;
    FilmRawIsp isp;
    FilmStatus status=film_raw_ccm_trial("film-raw-ccm-trial/v1",&isp);
    if(status!=FILM_OK)return status;
    float r[256],b[256];
    unsigned n=0;
    for(unsigned i=0;i<256;i++){
        unsigned x=(2*(i%16)+1)*s->width/32,y=(2*(i/16)+1)*s->height/32;
        FilmRgb v=s->pixels[y*s->width+x];
        float lo=fminf(v.r,fminf(v.g,v.b)),hi=fmaxf(v.r,fmaxf(v.g,v.b));
        if(lo>.015f&&hi<.95f&&hi<1.8f*lo){
            r[n]=v.g/v.r;b[n++]=v.g/v.b;
        }
    }
    if(n<16)return FILM_STATE;
    qsort(r,n,sizeof(float),compare);qsort(b,n,sizeof(float),compare);
    for(size_t i=0;i<(size_t)s->width*s->height;i++){
        FilmRgb v=s->pixels[i];
        float a=v.r*r[n/2],c=v.b*b[n/2],q[3];
        for(unsigned j=0;j<3;j++)q[j]=isp.ccm[3*j]*a+isp.ccm[3*j+1]*v.g+isp.ccm[3*j+2]*c;
        s->pixels[i]=(FilmRgb){q[0],q[1],q[2]};
    }
    return FILM_OK;
}
