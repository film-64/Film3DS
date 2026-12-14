#include "render_lab.h"
#if defined(FILM_AE_PROBE) || !defined(__3DS__)
#include "film_runtime_contract.h"
#include "raw_darkroom.h"
#include "color_encoding.h"
#include "roll.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

/* Batch20 arm 0/1/2 before_stream. Compare signed /256 and unit-row
 * hypotheses on identical RAW. No chart, manual black, gain or curve inputs. */
static FilmStatus profile(unsigned index,FilmRawIsp *isp)
{
    static const int words[3][9]={
        {432,-80,-80,-84,392,-30,-7,-109,385},
        FILM_BATCH20_ARM1,
        {431,-80,-80,-85,392,-31,-6,-107,382}
    };
    *isp=film_raw_isp_default();
    if(!index)return FILM_OK;
    if(index>6)return FILM_INVALID;
    const int *matrix=words[(index-1)%3];
    for(unsigned i=0;i<9;i+=3){
        float scale=index<=3?256.f:(float)(matrix[i]+matrix[i+1]+matrix[i+2]);
        if(scale<=0)return FILM_INVALID;
        for(unsigned j=i;j<i+3;j++)isp->ccm[j]=matrix[j]/scale;
    }
    return FILM_OK;
}

static FilmStatus sample(const char *dir,const char *p,const char *name,const FilmDevelopCanvas *canvas)
{
    char path[512];
    snprintf(path,sizeof path,"%s/%s_%s.ppm",dir,p,name);
    FILE *f=fopen(path,"wb");
    if(!f)return FILM_IO;
    size_t count=(size_t)canvas->width*canvas->height*3;
    uint8_t buf[768];
    bool ok=fprintf(f,"P6\n%u %u\n255\n",canvas->width,canvas->height)>0;
    for(size_t start=0;ok && start<count;start+=sizeof buf){
        size_t n=count-start<sizeof buf?count-start:sizeof buf;
        for(size_t j=0;j<n;j++)buf[j]=(canvas->pixels[start+j]+128u)/257u;
        ok=fwrite(buf,1,n,f)==n;
    }
    return fclose(f)==0 && ok?FILM_OK:FILM_IO;
}

/* Bake ONLY the fixed look. The user EV and both curves stay outside. */
static FilmStatus bake(const FilmLut *src,unsigned side,bool shaped,float limit,FilmLut *out)
{
    if(!src || !src->samples)return FILM_STATE;
    FilmRecipe recipe=film_default_recipe();
    recipe.profile.strength=1;
    FilmDevelopGrade g=film_develop_grade_prepare(src,&recipe);
    *out=(FilmLut){.size=side,.max={limit,limit,limit},.shadow_shaper=shaped,.has_transfer=true,
        .input=FILM_SRGB,.output=FILM_SRGB,.has_adapter=src->has_adapter,
        .bypass_raw_shoulder=src->bypass_raw_shoulder};
    out->samples=malloc(side*side*side*sizeof(FilmRgb));
    if(!out->samples)return FILM_NOMEM;
    float coord[33];
    for(unsigned i=0;i<side;i++){
        float x=i/(float)(side-1);
        coord[i]=limit*(shaped?x*sqrtf(x):x);
    }
    for(unsigned b=0;b<side;b++)for(unsigned j=0;j<side;j++)for(unsigned r=0;r<side;r++)
        out->samples[(b*side+j)*side+r]=film_develop_grade_pixel((FilmRgb){coord[r],coord[j],coord[b]},&g);
    return FILM_OK;
}

static FilmStatus ramp(const char *dir)
{
    char path[512];
    snprintf(path,sizeof path,"%s/ramp.csv",dir);
    FILE *f=fopen(path,"w");
    if(!f)return FILM_IO;
    fprintf(f,"linear,srgb,rec709,flog2c,roundtrip\n");
    for(int i=-1;i<=256;i++){
        float v=i<0?0.f:.18f*exp2f((i-160)/16.f);
        FilmRgb x={v,v,v},log=film_color_encode_linear(x,FILM_FLOG2C);
        fprintf(f,"%.9g,%.9g,%.9g,%.9g,%.9g\n",v,film_color_encode_linear(x,FILM_SRGB).r,
            film_color_encode_linear(x,FILM_REC709).r,log.r,film_color_decode_linear(log,FILM_FLOG2C).r);
    }
    bool ok=!ferror(f);
    return fclose(f)==0 && ok?FILM_OK:FILM_IO;
}

FilmStatus film_render_lab(const char *source,FilmRenderLab *lab,const FilmFrame *frame,
                           const FilmLut *look,const FilmLut *fuji)
{
    if(!source || strcmp(source,"film-darkroom-comparison/v1") || !film_runtime_source_valid(source))return FILM_STATE;
    if(!lab||!lab->dir||!lab->now_us||!lab->next||!frame||
       frame->source.format!=FILM_RAW10_RGGB||!frame->source.pixels)return FILM_INVALID;
    char path[512];
    snprintf(path,sizeof path,"%s/input.dng",lab->dir);
    uint32_t crc=film_roll_source_crc(&frame->source);
    FilmStatus ds=film_dng_write("film-dng-write/v1",path,frame);
    FilmFrame verify={0};
    if(ds==FILM_OK)ds=film_frame_read(path,&verify);
    if(ds==FILM_OK && film_roll_source_crc(&verify.source)!=crc)ds=FILM_CORRUPT;
    film_frame_free(&verify);
    FilmStatus rs=ramp(lab->dir);
    snprintf(path,sizeof path,"%s/color.csv",lab->dir);
    FILE *f=fopen(path,"w");
    if(!f)return FILM_IO;
    bool ok=fprintf(f,"profile,case,status,decode_us,bake_us,grade_us,width,height,raw_crc,lut_crc,dng,ramp\n")>0;
    const char *profiles[]={"identity","arm0","arm1","arm2","norm0","norm1","norm2"};
    enum {BASE,MINUS,PLUS,RAW,POST,BOTH,LOOK,FUJI,TRI,UNTAGGED,STACK,KNEE,WB,B17,B33,SHAPE,BRIGHT,CLAMPED,EXTENDED,CASES};
    const char *names[CASES]={"base","minus","plus","raw","post","both","look","fuji","tri","untagged","stack","knee","wb","b17","b33","shape17","bright","clamped","extended"};
    FilmLut baked[4]={{0}};
    FilmStatus built[4]={FILM_STATE,FILM_STATE,FILM_STATE,FILM_STATE};
    for(unsigned p=0;p<7 && !lab->cancelled;p++){
        FilmRawIsp isp;
        FilmRawScene full={0},half={0},small={0};
        uint64_t start=lab->now_us();
        FilmStatus input=profile(p,&isp);
        FilmDevelopOptions decode={.raw_isp=&isp};
        if(input==FILM_OK)input=film_raw_frame_scene(frame,&decode,&full);
        if(input==FILM_OK)input=film_raw_scene_preview_half(&full,&half);
        film_raw_scene_free(&full);
        if(input==FILM_OK)input=film_raw_scene_preview_half(&half,&small);
        film_raw_scene_free(&half);
        uint64_t decode_us=lab->now_us()-start;
        for(unsigned c=0;c<CASES;c++){
            if(!lab->next(profiles[p],names[c])){lab->cancelled=true;break;}
            FilmRecipe r=film_default_recipe();
            FilmDevelopOptions o={0};
            FilmStatus s=input;
            r.input_tone.value[FILM_TONE_EV]+=(c==PLUS||c>=BRIGHT)?1:c==MINUS?-1:0;
            if(c==RAW||c==BOTH||c==STACK||c==KNEE)o.raw_midtones+=.5f;
            if(c==POST||c==BOTH||c==STACK||c==KNEE)r.output_tone.value[FILM_TONE_MID]=.6f;
            if(c==KNEE)o.raw_shoulder=.75f;
            if(c==WB)r.white_balance.kelvin=4200;
            const FilmLut *src=c==LOOK?look:((c>=FUJI && c!=WB)?fuji:NULL);
            FilmLut view={0};
            uint64_t bake_us=0;
            if(c>=LOOK && c!=WB){
                if(!src || !src->samples){if(s==FILM_OK)s=FILM_UNSUPPORTED;}
                else view=*src;
                if(c==TRI)view.trilinear=true;
                if(c==UNTAGGED){view.has_transfer=false;view.vendor_transfer=false;}
                if(c>=B17 && c!=BRIGHT){
                    unsigned j=c==CLAMPED?1:c==EXTENDED?3:c-B17;
                    if(!p && c!=CLAMPED){
                        start=lab->now_us();
                        built[j]=bake(src,(c==B33||c==EXTENDED)?33:17,c==SHAPE,c==EXTENDED?2.f:1.f,&baked[j]);
                        bake_us=lab->now_us()-start;
                    }
                    if(s==FILM_OK)s=built[j];
                    view=baked[j];
                }
            }
            r.profile.strength=src?1:0;
            FilmDevelopCanvas canvas={0};
            start=lab->now_us();
            if(s==FILM_OK)s=film_raw_scene_grade("film-raw-scene-grade/v1",&small,&r,src?&view:NULL,&o,&canvas);
            uint64_t grade_us=lab->now_us()-start;
            if(s==FILM_OK)s=sample(lab->dir,profiles[p],names[c],&canvas);
            if(fprintf(f,"%s,%s,%s,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%u,%08" PRIx32 ",%08" PRIx32 ",%s,%s\n",
                profiles[p],names[c],film_status_name(s),decode_us,bake_us,grade_us,canvas.width,canvas.height,
                crc,src?src->source_crc32:0,film_status_name(ds),film_status_name(rs))<0 || fflush(f))ok=false;
            film_develop_canvas_free(&canvas);
            lab->done++;
            if(s!=FILM_OK)lab->failed++;
        }
        film_raw_scene_free(&small);
    }
    for(unsigned j=0;j<4;j++)film_lut_free(&baked[j]);
    if(fclose(f))ok=false;
    return ok && ds==FILM_OK && rs==FILM_OK?FILM_OK:FILM_IO;
}
#endif
