#include "raw_capture.h"
#include "film_runtime_contract.h"
#include "raw_darkroom.h"
#include "layered_grain.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {uint16_t reg[65536],seq;unsigned writes,frames,retained,locks,unlocks,fixed_reads,raw_frames,retained_frame,settle_events;uint16_t fail_read_address;int fail_frame;unsigned fail_write_at, geometry_writes;bool fail_restore,wrong_hold,native_channels,fail_post_hold,fail_idle;uint16_t expected_coarse,expected_gain,lock_coarse,failed_address,failed_expected,failed_observed;} Sensor;
static FilmStatus rd(void *ctx,bool mcu,uint16_t a,uint16_t *v)
{Sensor *s=ctx;if(!mcu&&(a==0||a==0x3002||a==0x3004||a==0x3040||a==0x300a))++s->fixed_reads;
 if(s->fail_read_address&&s->fail_read_address==a)return FILM_DEVICE;*v=mcu?s->seq:s->reg[a];if((s->wrong_hold&&s->writes&&a==0x3056)||(s->fail_post_hold&&s->retained&&a==0x3056))*v^=1;return FILM_OK;}
static FilmStatus wr(void *ctx,bool mcu,uint16_t a,uint16_t v)
{Sensor *s=ctx;++s->writes;if(a==0x3006||a==0x3008||a==0x321c||a==0x3330||a==0x3400)++s->geometry_writes;
 if(s->fail_restore&&a==0x3006&&v==487)return FILM_DEVICE;
 if(mcu)s->seq=v;else s->reg[a]=v;
 return s->writes==s->fail_write_at?FILM_DEVICE:FILM_OK;}
static FilmStatus lock(void *ctx){Sensor *s=ctx;++s->locks;if(s->lock_coarse){s->reg[0x3012]=s->lock_coarse;s->expected_coarse=s->lock_coarse;}return FILM_OK;}
static FilmStatus unlock(void *ctx){++((Sensor *)ctx)->unlocks;return FILM_OK;}
static FilmStatus idle(void *ctx){return ((Sensor *)ctx)->fail_idle?FILM_DEVICE:FILM_OK;}
static FilmStatus frame(void *ctx,bool retained,bool raw)
{
    Sensor *s=ctx;++s->frames;if(raw)++s->raw_frames;if((int)s->frames==s->fail_frame)return FILM_DEVICE;
    if(raw){assert(s->reg[0x3006]==479&&s->reg[0x3008]==639);assert((s->reg[0x3330]&0x40)&&s->reg[0x3012]==s->expected_coarse);}
    else assert(s->reg[0x3006]==487&&s->reg[0x3008]==647);
    if(raw)assert(s->reg[0x3056]==s->expected_gain&&s->reg[0x3058]==s->expected_gain+(s->native_channels?7:0)&&s->reg[0x305a]==s->expected_gain+(s->native_channels?14:0)&&s->reg[0x305c]==s->expected_gain+(s->native_channels?25:0));
    if(retained){assert(raw);++s->retained;s->retained_frame=s->frames;}return FILM_OK;
}
static void setup(Sensor *s)
{memset(s,0,sizeof *s);s->reg[0]=8832;s->reg[0x3006]=487;s->reg[0x3008]=647;s->reg[0x3040]=0x25;s->reg[0x300a]=704;s->seq=13;s->reg[0x3012]=s->expected_coarse=128;
    s->expected_gain=528;s->reg[0x3056]=s->reg[0x3058]=s->reg[0x305a]=s->reg[0x305c]=528;}
static void observe(void *ctx,const char *phase,uint16_t a,uint16_t expected,uint16_t actual,FilmStatus status)
{Sensor *s=ctx;if(!strcmp(phase,"raw_settle"))++s->settle_events;if(!strcmp(phase,"verify_reg")&&status!=FILM_OK){s->failed_address=a;s->failed_expected=expected;s->failed_observed=actual;}}
static void transaction(void)
{
    Sensor *s=calloc(1,sizeof *s);assert(s);setup(s);Sensor before=*s;
    FilmRawCaptureIo io={s,rd,wr,lock,frame,idle,unlock,observe};
    FilmRawPreparation prepared={0};FilmRawCaptureResult result;
    assert(!film_raw_qa_token_valid(NULL)&&!film_raw_qa_token_valid("bad")&&!film_raw_qa_token_valid("0123456789abcdef0123456789abcdeg"));
    assert(film_raw_qa_token_valid("0123456789abcdef0123456789abcdef"));
    assert(film_raw_capture_prepare("scheduler_decision:admitted",io,1,&prepared)==FILM_STATE&&prepared.state!=FILM_RAW_READY&&!s->fixed_reads);
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,1,&result)==FILM_STATE&&!s->writes&&!s->frames);
    assert(film_raw_capture_prepare("film-camera-raw-prepare/v1",io,1,&prepared)==FILM_OK&&prepared.state==FILM_RAW_READY);
    unsigned fixed=s->fixed_reads;
    assert(film_raw_capture_transaction_result("unknown",io,&prepared,1,&result)==FILM_STATE&&!s->writes);
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,2,&result)==FILM_STATE&&!s->writes);
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,1,&result)==FILM_OK);
    assert(s->frames==3&&s->raw_frames==1&&s->retained==1&&s->retained_frame==2&&!s->settle_events);
    assert(s->fixed_reads==fixed&&s->locks==1&&s->unlocks==1);
    assert(!memcmp(s->reg,before.reg,sizeof s->reg)&&s->seq==before.seq);
    for(int fail=1;fail<=3;++fail){setup(s);s->fail_frame=fail;
        assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,1,&result)==FILM_DEVICE);
        assert(s->raw_frames<=1&&!memcmp(s->reg,before.reg,sizeof s->reg)&&s->seq==before.seq);
    }
    for (unsigned attempted = 1; attempted <= 5; ++attempted) {
        setup(s);
        s->fail_write_at = attempted + 1; /* Reply fails after applying this geometry write. */
        assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,1,&result)==FILM_DEVICE);
        assert(result.camera_outcome==FILM_RAW_CAMERA_RESTORED && !result.raw_valid && !s->raw_frames);
        assert(s->geometry_writes == 2 * attempted && s->frames == 2);
        assert(!memcmp(s->reg,before.reg,sizeof s->reg) && s->seq == before.seq);
    }
    setup(s);s->fail_read_address=0x300a;
    assert(film_raw_capture_prepare("film-camera-raw-prepare/v1",io,2,&prepared)==FILM_DEVICE);
    assert(prepared.state==FILM_RAW_RETRYABLE && !s->writes && !s->frames);
    setup(s);s->reg[0]=0;
    assert(film_raw_capture_prepare("film-camera-raw-prepare/v1",io,2,&prepared)==FILM_STATE&&prepared.state==FILM_RAW_UNSUPPORTED&&!s->writes&&!s->frames);
    assert(s->failed_address==0&&s->failed_expected==8832&&s->failed_observed==0);
    setup(s);s->reg[0x3330]=0x40;
    assert(film_raw_capture_prepare("film-camera-raw-prepare/v1",io,2,&prepared)==FILM_STATE&&prepared.state==FILM_RAW_LOST&&!s->writes);
    setup(s);assert(film_raw_capture_prepare("film-camera-raw-prepare/v1",io,3,&prepared)==FILM_OK);
    s->wrong_hold=true;assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_STATE&&!s->retained);
    setup(s);s->fail_restore=true;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)!=FILM_OK);
    assert(result.raw_received&&result.raw_valid&&result.camera_outcome==FILM_RAW_CAMERA_LOST&&result.capture_status==FILM_OK);
    setup(s);s->fail_frame=2;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_DEVICE);
    assert(!result.raw_received&&!result.raw_valid&&result.camera_outcome==FILM_RAW_CAMERA_RESTORED&&s->raw_frames==1);
    setup(s);s->fail_post_hold=true;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)!=FILM_OK);
    assert(result.raw_received&&!result.raw_valid&&s->raw_frames==1);
    setup(s);s->fail_idle=true;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_DEVICE);
    assert(result.raw_valid&&result.camera_outcome==FILM_RAW_CAMERA_LOST&&result.restore_status==FILM_DEVICE);
    setup(s);s->fail_read_address=0x3058;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_DEVICE);
    assert(!s->writes&&!s->frames&&s->unlocks==1&&result.camera_outcome==FILM_RAW_CAMERA_RESTORED);
    for(int step=FILM_HW_MIN;step<=FILM_HW_MAX;++step){setup(s);unsigned i=(unsigned)(step-FILM_HW_MIN);
        s->reg[0x3012]=s->expected_coarse=film_hw_coarse[i];s->expected_gain=film_hw_core[i];
        s->reg[0x3056]=s->reg[0x3058]=s->reg[0x305a]=s->reg[0x305c]=s->expected_gain;
        assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_OK);
    }
    setup(s);prepared.prepared_manual=true;prepared.prepared_exposure[0]=128;
    for(unsigned i=1;i<5;++i)prepared.prepared_exposure[i]=528;
    s->reg[0x3012]=117;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_STATE);
    assert(!s->writes&&!s->frames&&result.manual_drift&&result.camera_outcome==FILM_RAW_CAMERA_RESTORED);
    prepared.prepared_manual=false;
    setup(s);s->lock_coarse=117;s->native_channels=true;s->expected_gain=s->reg[0x3056]=530;
    s->reg[0x3058]=537;s->reg[0x305a]=544;s->reg[0x305c]=555;
    assert(film_raw_capture_transaction_result("film-camera-raw-capture/v1",io,&prepared,3,&result)==FILM_OK&&s->reg[0x3012]==117);
    free(s);puts("PASS prepared-epoch shutter, zero fixed probes per shot, first RAW retention, no discarded RAW/retry, reverse restore and failure safety");
}

static FilmStatus sum_mix(unsigned w,unsigned h,const float *planes,float *noise)
{for(size_t i=0;i<(size_t)w*h;++i)noise[i]=planes[3*i]+planes[3*i+1]+planes[3*i+2];return FILM_OK;}
static FilmStatus fail_mix(unsigned w,unsigned h,const float *p,float *n){(void)w;(void)h;(void)p;(void)n;return FILM_DEVICE;}
static void denoise(void)
{
    FilmRgb rgb[25],before[25];for(unsigned i=0;i<25;++i)rgb[i]=(FilmRgb){.4f,.4f,.4f};rgb[12]=(FilmRgb){.8f,.25f,.7f};memcpy(before,rgb,sizeof rgb);
    assert(film_darkroom_denoise("film-darkroom-denoise/v1",rgb,5,5,0)==FILM_OK&&!memcmp(before,rgb,sizeof rgb));
    assert(film_darkroom_denoise("unknown",rgb,5,5,1)==FILM_STATE);
    assert(film_darkroom_denoise("film-darkroom-denoise/v1",rgb,5,5,1)==FILM_OK&&memcmp(before,rgb,sizeof rgb));
    for(unsigned i=0;i<25;++i){float a=.2126f*before[i].r+.7152f*before[i].g+.0722f*before[i].b;
        float b=.2126f*rgb[i].r+.7152f*rgb[i].g+.0722f*rgb[i].b;assert(fabsf(a-b)<1e-6f);}
    FilmFrame f={.recipe=film_default_recipe()};assert(film_image_alloc(&f.source,16,12,FILM_RAW10_RGGB)==FILM_OK);
    for(unsigned i=0;i<192;++i){f.source.pixels[2*i]=50;f.source.pixels[2*i+1]=0;}
    /* A continuous red detail survives RAW defect correction and exercises
     * the separate post-demosaic chroma filter. */
    for (unsigned x = 0; x < 16; x += 2) f.source.pixels[2*(4*16+x)] = 250;
    uint8_t raw[384];memcpy(raw,f.source.pixels,sizeof raw);
    FilmRawPrepared base={0},zero={0},clean={0};FilmDevelopOptions options={0};
    FilmRawScene scene = {0};
    f.source.pixels[1] = 4; /* bits above RAW10 */
    assert(film_raw_frame_prepare(&f,NULL,&base)==FILM_CORRUPT && !base.pixels);
    assert(film_raw_frame_scene(&f,NULL,&scene)==FILM_CORRUPT && !scene.pixels);
    f.source.pixels[1] = raw[1];
    assert(film_raw_frame_scene(&f,NULL,&scene)==FILM_OK);
    assert(!memcmp(raw,f.source.pixels,sizeof raw));
    film_raw_scene_free(&scene);
    assert(film_raw_frame_prepare(&f,NULL,&base)==FILM_OK);
    assert(film_raw_frame_prepare(&f,&options,&zero)==FILM_OK&&!memcmp(base.pixels,zero.pixels,192*sizeof(FilmRgb)));
    options.chroma_denoise=1;assert(film_raw_frame_prepare(&f,&options,&clean)==FILM_OK);
    assert(memcmp(base.pixels,clean.pixels,192*sizeof(FilmRgb))&&!memcmp(raw,f.source.pixels,sizeof raw));
    film_raw_prepared_free(&base);film_raw_prepared_free(&zero);film_raw_prepared_free(&clean);film_frame_free(&f);
    puts("PASS darkroom-only denoise, exact zero, luma preservation, explicit effect and immutable RAW source");
}
static void raw_noise(void)
{
    FilmFrame f={.recipe=film_default_recipe()};
    assert(film_image_alloc(&f.source,32,32,FILM_RAW10_RGGB)==FILM_OK);
    FilmDevelopOptions o={.raw_denoise=1};
    FilmRawScene base={0},low={0},high={0};
    for(unsigned i=0;i<1024;i++){
        unsigned x=i%32,y=i/32;
        int sign=((x/2+y/2)%2)?1:-1;
        int v=(x<16?200:800)+sign*((x%2==y%2)?4:2);
        f.source.pixels[2*i]=v>>2;f.source.pixels[2*i+1]=v&3;
    }
    uint8_t before[2048];memcpy(before,f.source.pixels,sizeof before);
    assert(film_raw_frame_scene(&f,&o,&low)==FILM_UNSUPPORTED&&!low.pixels);
    f.exposure_words[2]=544;f.exposure_words[5]=545;
    assert(film_raw_frame_scene(&f,&o,&low)==FILM_UNSUPPORTED&&!low.pixels);
    assert(!film_raw_noise_supported(543,543)&&!film_raw_noise_supported(567,567));
    f.exposure_words[5]=544;
    assert(film_raw_frame_scene(&f,NULL,&base)==FILM_OK);
    assert(film_raw_frame_scene(&f,&o,&low)==FILM_OK);
    f.exposure_words[2]=f.exposure_words[5]=566;
    assert(film_raw_frame_scene(&f,&o,&high)==FILM_OK);
    double luma[3]={0},chroma[3]={0};
    const FilmRawScene *images[]={&base,&low,&high};
    for(unsigned t=0;t<3;t++)for(unsigned y=4;y<28;y++)for(unsigned x=4;x<28;x++){
        if(x>=12&&x<20)continue;
        FilmRgb q=images[t]->pixels[32*y+x];
        float err=(.2126f*q.r+.7152f*q.g+.0722f*q.b)*1023-(x<16?200:800);
        luma[t]+=err*err;
        chroma[t]+=(q.r-q.g)*(q.r-q.g)+(q.b-q.g)*(q.b-q.g);
    }
    assert(luma[2]<luma[1]&&luma[1]<luma[0]);
    assert(chroma[2]<chroma[1]&&chroma[1]<chroma[0]);
    assert(high.pixels[16*32+16].r-high.pixels[16*32+14].r>.57f);
    assert(!memcmp(f.source.pixels,before,sizeof before));
    film_raw_scene_free(&base);film_raw_scene_free(&low);film_raw_scene_free(&high);
    /* Strong red/blue steps in both axes, on and between Bayer cells.
     * The filter must add no cross-edge mixing at either gain endpoint. */
    for(unsigned axis=0;axis<2;axis++)for(unsigned split=15;split<=16;split++)
    for(unsigned gain=544;gain<=566;gain+=22){
        f.exposure_words[2]=f.exposure_words[5]=gain;
        for(unsigned i=0;i<1024;i++){
            unsigned x=i%32,y=i/32;
            bool red=(axis?y:x)<split;
            unsigned v=(x%2!=y%2)?180:((x%2==0)==red?960:30);
            f.source.pixels[2*i]=v>>2;f.source.pixels[2*i+1]=v&3;
        }
        assert(film_raw_frame_scene(&f,NULL,&base)==FILM_OK);
        assert(film_raw_frame_scene(&f,&o,&high)==FILM_OK);
        assert(!memcmp(base.pixels,high.pixels,1024*sizeof(FilmRgb)));
        film_raw_scene_free(&base);film_raw_scene_free(&high);
    }
    o.raw_denoise=NAN;
    assert(film_raw_frame_scene(&f,&o,&low)==FILM_INVALID&&!low.pixels);
    film_frame_free(&f);
    puts("PASS RAW sensor noise, luma and chroma reduction, edge and input preservation");
}

static void sensor_levels(void)
{
    FilmFrame f={.recipe=film_default_recipe(),.raw_black={20,40,60,80},.raw_white=980};
    assert(film_image_alloc(&f.source,16,12,FILM_RAW10_RGGB)==FILM_OK);
    for(unsigned i=0;i<192;i++){
        unsigned v=(f.raw_white+f.raw_black[(i/16%2)*2+i%2])/2;
        f.source.pixels[2*i]=v>>2;f.source.pixels[2*i+1]=v&3;
    }
    char file[]="/tmp/film-levels-XXXXXX";
    int fd=mkstemp(file);assert(fd>=0);close(fd);unlink(file);
    assert(film_frame_write(file,&f)==FILM_OK);
    FilmFrame copy={0};assert(film_frame_read(file,&copy)==FILM_OK);
    assert(copy.raw_white==980&&!memcmp(copy.raw_black,f.raw_black,sizeof f.raw_black));
    FilmRawScene scene={0};
    FilmRawIsp isp=film_raw_isp_default();isp.wb[0]=1.5f;
    FilmDevelopOptions options={.raw_isp=&isp};
    assert(film_raw_frame_scene(&copy,&options,&scene)==FILM_OK);
    for(unsigned i=0;i<192;i++){
        FilmRgb c=scene.pixels[i];
        assert(fabsf(c.r-.75f)<1e-6f&&fabsf(c.g-.5f)<1e-6f&&fabsf(c.b-.5f)<1e-6f);
    }
    film_raw_scene_free(&scene);
    isp.white=1000;isp.wb[0]=1;
    assert(film_raw_frame_scene(&copy,&options,&scene)==FILM_OK);
    assert(fabsf(scene.pixels[0].r-.5f)<1e-6f&&fabsf(scene.pixels[17].b-.53f)<1e-6f);
    film_raw_scene_free(&scene);
    isp.black[2]=1000;
    FilmRawPrepared prepared={0};
    assert(film_raw_frame_prepare(&copy,&options,&prepared)==FILM_INVALID&&!prepared.pixels);
    assert(film_raw_frame_scene(&copy,&options,&scene)==FILM_INVALID&&!scene.pixels);
    film_frame_free(&copy);
    f.raw_black[3]=980;
    assert(film_dng_write("film-dng-write/v1",file,&f)==FILM_INVALID);
    FILE *fp=fopen(file,"rb+");assert(fp);
    unsigned char header[512];assert(fread(header,1,sizeof header,fp)==sizeof header);
    unsigned pos=10;
    while(pos<10+12u*header[8]&&header[pos]+256*header[pos+1]!=50717)pos+=12;
    assert(pos<10+12u*header[8]&&!fseek(fp,pos+8,SEEK_SET));
    assert(fputc(80,fp)==80&&fputc(0,fp)==0&&!fclose(fp));
    assert(film_frame_read(file,&copy)==FILM_CORRUPT&&!copy.source.pixels);
    unlink(file);film_frame_free(&f);
    puts("PASS DNG four phase levels, profile precedence and malformed levels");
}
static void app(void)
{
    FilmFrame f={.recipe=film_default_recipe()};assert(film_image_alloc(&f.source,16,12,FILM_RAW10_RGGB)==FILM_OK);
    for(unsigned i=0;i<192;++i){unsigned v=100+i%100;f.source.pixels[2*i]=v>>2;f.source.pixels[2*i+1]=v&3;}
    f.recipe.grain_amount=.5f;uint8_t before[384];memcpy(before,f.source.pixels,384);
    char file[]="/tmp/filmraw-app-XXXXXX";int fd=mkstemp(file);assert(fd>=0);close(fd);unlink(file);
    assert(film_frame_write(file,&f)==FILM_OK);FilmFrame loaded={0};assert(film_frame_read(file,&loaded)==FILM_OK);
    assert(loaded.source.format==FILM_RAW10_RGGB&&!memcmp(before,loaded.source.pixels,384));unlink(file);
    FilmGrainProfile profile;FILE *pf=fopen("romfs/grain/medium.f3g","rb");assert(pf&&film_grain_profile_load(pf,&profile)==FILM_OK);fclose(pf);
    FilmDevelopOptions o={.layered_grain=true,.grain=FILM_GRAIN_MEDIUM,.grain_size=1,.grain_shadow=.8f,.grain_mid=1.1f,.grain_highlight=.7f,
        .grain_renderer=film_grain_layered_texture,.grain_profile=&profile};
    FilmImage image={0};assert(film_develop_with_options(&loaded,NULL,&o,&image)==FILM_OK);assert(image.width==16&&image.height==12);
    FilmImage reference={0};assert(film_image_alloc(&reference,16,12,FILM_RGB24)==FILM_OK);memcpy(reference.pixels,image.pixels,576);
    FilmLayeredGrain grain={.amount=.5f,.size=1,.coarse=.5f,.shadow=.8f,.mid=1.1f,.highlight=.7f,.reference_width=16,.seed=64};
    assert(film_grain_layered_mix("film-grain-layered/v1",&image,&grain,&profile,NULL,fail_mix)==FILM_DEVICE);
    assert(!memcmp(reference.pixels,image.pixels,576));
    assert(film_grain_layered_mix("film-grain-layered/v1",&image,&grain,&profile,NULL,sum_mix)==FILM_OK);
    assert(film_grain_layered_texture("film-grain-layered/v1",&reference,&grain,&profile,NULL)==FILM_OK);
    assert(!memcmp(reference.pixels,image.pixels,576));assert(!memcmp(before,f.source.pixels,384));
    char plain[128],look[128];snprintf(plain,sizeof plain,"%s-plain.jpg",file);snprintf(look,sizeof look,"%s-look.jpg",file);
    assert(film_raw_export_pair(&loaded,NULL,&o,plain,look)==FILM_OK);
    assert(film_raw_export_pair(&loaded,NULL,&o,plain,look)==FILM_STATE);unlink(plain);unlink(look);
    FilmLut lut={.size=17,.max={1,1,1},.samples=calloc(17*17*17,sizeof(FilmRgb))};assert(lut.samples);
    for(unsigned i=0;i<17*17*17;++i)lut.samples[i]=(FilmRgb){.1f,.2f,.7f};
    strcpy(loaded.recipe.lut_id,"explicit-test-look");loaded.recipe.profile.strength=1;
    assert(film_raw_export_pair(&loaded,&lut,&o,plain,look)==FILM_OK);
    FILE *a=fopen(plain,"rb"),*b=fopen(look,"rb");assert(a&&b);bool different=false;
    for(;;){int x=fgetc(a),y=fgetc(b);if(x!=y){different=true;break;}if(x==EOF)break;}
    assert(different);fclose(a);fclose(b);unlink(plain);unlink(look);film_lut_free(&lut);
    film_image_free(&reference);film_image_free(&image);film_frame_free(&loaded);film_frame_free(&f);
    uint8_t *wire=calloc(614400,1);assert(wire);for(unsigned i=0;i<307200;++i){wire[2*i]=50;wire[2*i+1]=i&3;}
    char bin[128];snprintf(bin,sizeof bin,"%s.bin",file);FILE *input=fopen(bin,"wb");assert(input&&fwrite(wire,1,614400,input)==614400);fclose(input);
    assert(film_raw_import("startup_warmup",bin,file)==FILM_STATE);
    assert(film_raw_import("film-app-raw-import/v1",bin,file)==FILM_OK);
    assert(film_raw_import("film-app-raw-import/v1",bin,file)==FILM_STATE);
    assert(film_frame_read(file,&loaded)==FILM_OK&&!memcmp(loaded.source.pixels,wire,614400));film_frame_free(&loaded);unlink(file);
    wire[9]=4;input=fopen(bin,"wb");assert(input&&fwrite(wire,1,614400,input)==614400);fclose(input);
    assert(film_raw_import("film-app-raw-import/v1",bin,file)==FILM_CORRUPT);assert(access(file,F_OK)!=0);
    unlink(bin);free(wire);
    puts("PASS app RAW DNG roundtrip, actual darkroom path, pair export/no-overwrite, density mixer equivalence and failure atomicity");
}
int main(void){transaction();denoise();raw_noise();sensor_levels();app();return 0;}
