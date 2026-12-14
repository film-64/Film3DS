#include "pica_suite.h"
#include "film_runtime_contract.h"
#include "color_encoding.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#if defined(FILM_AE_PROBE) || !defined(__3DS__)
const char *const p_names[PCOUNT]={"copy","ev_plus","ev_minus","wb","ccm","fused","vram","bounce",
    "batch_full","batch_dirty","grain3","grain_split","raw_curve","post_curve","atlas17","atlas33","atlas_hdr","stack17","stack33","stack_sqrt"};
static bool allowed(const char *s)
{return s && !strcmp(s,"film-pica-suite/v1") && film_runtime_source_valid(s);}
uint8_t p_byte(float v){return v<=0?0:v>=1?255:(uint8_t)(v*255+.5f);}
static const int matrix[9]={412,-78,-78,-79,363,-29,-7,-104,367};
static const float wb[3]={1.2f,.9f,1.1f};
static bool emit(PPass *p,POp op,PSrc a,PSrc b,PSrc c,unsigned ch,unsigned scale,float r,float g,float blue)
{
    if(p->count>=6 || ch>3 || (scale!=1 && scale!=2))return false;
    PSrc src[]={a,b,c};
    for(unsigned i=0;i<3;i++)if(src[i]<=T2)p->units|=1u<<src[i];
    p->ops[p->count++]=(PStage){op,a,b,c,ch,scale,{p_byte(r),p_byte(g),p_byte(blue)}};
    return true;
}
/* PICA clamps each stage. Factor the negative off-diagonal terms before
 * diagonal gain. This is valid only for positive diagonals and nonpositive
 * cross terms. One RGB constant per stage, one stage left for fused WB/EV. */
static bool ccm(PPass *p)
{
    for(unsigned j=0;j<3;j++){
        float a[3];
        for(unsigned i=0;i<3;i++)a[i]=i==j?0:-matrix[3*i+j]/(float)matrix[4*i];
        if(!emit(p,j?MAD:MUL,T0,CONST_RGB,j?PREV:CONST_RGB,j+1,1,a[0],a[1],a[2]))return false;
    }
    return emit(p,SUB,T0,PREV,CONST_RGB,0,1,0,0,0) &&
        emit(p,MUL,PREV,CONST_RGB,CONST_RGB,0,2,matrix[0]/512.f,matrix[4]/512.f,matrix[8]/512.f);
}
FilmStatus p_compile(const char *source,PMode m,PPlan *out)
{
    if(!allowed(source))return FILM_STATE;
    if(!out || (unsigned)m>=PCOUNT)return FILM_INVALID;
    PPlan q={.mode=m,.passes=1};
    PPass *p=q.pass;
    bool ok=false;
    switch(m){
    case COPY:ok=emit(p,REP,T0,CONST_RGB,CONST_RGB,0,1,0,0,0);break;
    case EV_UP:case EV_DOWN:case WB_GAIN:{
        float k=m==EV_UP?1:.5f;
        ok=m==WB_GAIN?emit(p,MUL,T0,CONST_RGB,CONST_RGB,0,2,wb[0]/2,wb[1]/2,wb[2]/2):
            emit(p,MUL,T0,CONST_RGB,CONST_RGB,0,m==EV_UP?2:1,k,k,k);break;}
    case CCM:case FUSED:case RESIDENT:case ROUNDTRIP:case BATCH:case DIRTY:
        ok=ccm(p);
        if(m==CCM)break;
        if(m==RESIDENT || m==ROUNDTRIP){p++;q.passes++;}
        ok=ok&&emit(p,MUL,p==q.pass?PREV:T0,CONST_RGB,CONST_RGB,0,1,wb[0]/2,wb[1]/2,wb[2]/2);
        break;
    case GRAIN3:case GRAIN_SPLIT:
        ok=emit(p,MUL,T0,T1,CONST_RGB,0,2,0,0,0);
        if(m==GRAIN_SPLIT){p++;q.passes++;}
        ok=ok&&emit(p,MUL,m==GRAIN3?PREV:T0,T2,CONST_RGB,0,2,0,0,0);break;
    case RAW_GAIN:case POST_GAIN:ok=emit(p,MUL,T0,T1,CONST_RGB,0,2,0,0,0);break;
    case CUBE17:case CUBE33:case CUBE_HDR:case STACK17:case STACK33:case STACK_SQRT:
        ok=emit(p,LERP,T1,T0,VERT,0,1,0,0,0);break;
    default:return FILM_INVALID;
    }
    if(!ok)return FILM_UNSUPPORTED;
    *out=q;return FILM_OK;
}
float p_luma(FilmRgb a){return .2126f*a.r+.7152f*a.g+.0722f*a.b;}
unsigned p_noise(unsigned i,unsigned layer)
{
    unsigned n=(i+1)*2654435761u+layer*2246822519u;
    n^=n>>16;n*=0x7feb352du;n^=n>>15;
    return 116+n%24;
}
void p_input(const FilmRawScene *scene,unsigned tx,unsigned ty,FilmRgb *src)
{
    for(unsigned y=0;y<PH;y++)for(unsigned x=0;x<PW;x++){
        float u=x/(float)(PW-1),v=y/(float)(PH-1);
        FilmRgb a={u,v,((x*17+y*13)%256)/255.f};
        if(y<16)a=(FilmRgb){u,u,u};
        if(y>=PH-16)a=(FilmRgb){2*u,1.5f*u,u};
        if(scene)a=scene->pixels[(ty*PH+y)*scene->width+tx*PW+x];
        src[y*PW+x]=a;
    }
}
static float scalar(PMode m,float y,const PTable *t)
{
    if(m==RAW_GAIN)return exp2f(.5f*fmaxf(0,1-fabsf(log2f(fmaxf(y,1e-10f)/.18f))/6));
    if(y<=1e-6f)return 1;
    FilmRgb c=film_color_encode_linear((FilmRgb){y,y,y},FILM_SRGB);
    c=film_develop_grade_pixel(c,&t->grade);
    return film_color_decode_linear(c,FILM_SRGB).r/y;
}
static FilmRgb look(FilmRgb a,const PTable *t)
{
    if(t->stack){
        float g=2*scalar(RAW_GAIN,2*p_luma(a),t);
        a=(FilmRgb){a.r*g,a.g*g,a.b*g};
    }
    return film_develop_grade_pixel(film_color_encode_linear(a,FILM_SRGB),&t->grade);
}
FilmStatus p_table(const char *source,PMode m,const FilmLut *lut,PTable *t)
{
    if(!allowed(source))return FILM_STATE;
    if(!t || (unsigned)m>=PCOUNT)return FILM_INVALID;
    *t=(PTable){.recipe=film_default_recipe()};
    t->stack=m>=STACK17;t->shaped=m==STACK_SQRT;
    if(m==POST_GAIN||t->stack)t->recipe.output_tone.value[FILM_TONE_MID]=.6f;
    if(m>=CUBE17 && (!lut||!lut->samples||!lut->has_transfer||lut->input!=FILM_FLOG2C||lut->output!=FILM_REC709))return FILM_UNSUPPORTED;
    t->grade=film_develop_grade_prepare(m>=CUBE17?lut:NULL,&t->recipe);
    if(m==RAW_GAIN || m==POST_GAIN)
        for(unsigned i=0;i<1024;i++)t->gains[i]=scalar(m,i/1023.f,t);
    if(m<CUBE17)return FILM_OK;
    t->side=(m==CUBE17||m==STACK17)?17:33;t->limit=m>=CUBE_HDR?2:1;
    unsigned n=t->side;
    t->cube=malloc(n*n*n*sizeof(FilmRgb));
    if(!t->cube)return FILM_NOMEM;
    for(unsigned i=0;i<n*n*n;i++){
        float k=t->limit/(n-1);
        FilmRgb a={k*(i%n),k*(i/n%n),k*(i/n/n)};
        if(t->shaped)a=(FilmRgb){a.r*a.r/2,a.g*a.g/2,a.b*a.b/2};
        t->cube[i]=look(a,t);
    }
    return FILM_OK;
}
static float sat(float a){return a<0?0:a>1?1:a;}
void p_reference(PMode m,const PTable *t,const FilmRgb *src,uint8_t *out,bool fast)
{
    FilmLut cube={.size=t->side,.max={t->limit,t->limit,t->limit},.samples=t->cube,.trilinear=true};
    for(unsigned i=0;i<PN;i++){
        FilmRgb a=src[i];float v[]={a.r,a.g,a.b};
        if(m>=CUBE17){
            if(fast&&t->shaped)a=(FilmRgb){sqrtf(2*fmaxf(a.r,0)),sqrtf(2*fmaxf(a.g,0)),sqrtf(2*fmaxf(a.b,0))};
            FilmRgb b=fast?film_lut_sample(&cube,a):look(a,t);
            v[0]=b.r;v[1]=b.g;v[2]=b.b;
        }else if(m==RAW_GAIN||m==POST_GAIN){
            float y=p_luma(a),x=sat(y)*1023;unsigned j=(unsigned)x;
            float g=fast?t->gains[j]+(j==1023?0:(x-j)*(t->gains[j+1]-t->gains[j])):scalar(m,y,t);
            for(unsigned c=0;c<3;c++)v[c]*=g;
        }else for(unsigned c=0;c<3;c++){
            if(m==EV_UP)v[c]*=2;
            if(m==EV_DOWN)v[c]*=.5f;
            if(m==WB_GAIN)v[c]*=wb[c];
            if(m>=CCM&&m<=DIRTY){
                const int *r=matrix+3*c;
                v[c]=sat((a.r*r[0]+a.g*r[1]+a.b*r[2])/256.f);
                if(m!=CCM)v[c]*=wb[c]/2;
            }
            if(m==GRAIN3||m==GRAIN_SPLIT)
                v[c]=sat(v[c]*p_noise(i,0)*2/255.f)*p_noise(i,1)*2/255.f;
        }
        for(unsigned c=0;c<3;c++)out[3*i+c]=p_byte(v[c]);
    }
}
#endif
