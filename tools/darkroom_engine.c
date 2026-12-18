/* Headless Film3DS darkroom: develop a real DNG using the shared production engine. */
#include "darkroom.h"
#include "layered_grain.h"
#include "lut_catalog.h"
#include "gray_capture.h"
#include "roll.h"
#include "raw_darkroom.h"

#include <errno.h>
#include <float.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static int usage(FILE *out)
{
    fputs("Usage: film-darkroom INPUT.DNG NEW.JPG [--isp off|shot-wb|shot-wb-ccm|trial|auto]\n"
          "       [--raw-profile FILE.f3isp] [--meter | --match-preview FILE.F3Y] [--ev EV] [--denoise 0..1]\n"
          "       [--post-ev EV] [--color -1..1] [--curve-shadows -1..1]\n"
          "       [--curve-mid -1..1] [--curve-high -1..1] [--halation] [--sharpness -5..5]\n"
          "       [--lut FILE.cube] [--lut-strength 0..1] [--aspect 4:3|3:2|1:1|16:9] [--scale 1|1.5|2]\n"
          "       [--grain 0..1 --grain-profile FILE.f3g] [--grain-noise-budget] [--recover-highlights]\n"
          "       [--preset FILE.F3DP] [--preview-dir DIR] [--bake-lut | --lut-bake-dir DIR] [--stage-report]\n"
          "       [--raw-shadows EV] [--raw-mid EV] [--raw-high EV] [--raw-shoulder 0..0.95] [--raw-local 0..1]\n"
          "       film-darkroom --save-preset FILE.F3DP [options]\n"
          "       film-darkroom --batch OUTPUT_DIR [options] -- INPUT.DNG ...\n"
          "       film-darkroom --set-grain-seed INPUT.DNG 2..4294967295\n",out);
    return out==stdout?0:2;
}

static bool number(const char *text,float *value)
{
    char *end;
    errno=0;
    float result=strtof(text,&end);
    if(errno||end==text||*end||!isfinite(result))return false;
    *value=result;
    return true;
}

static int choice(const char *arg,const char *const *values,unsigned size)
{
    for(unsigned i=0;i<size;i++)if(!strcmp(arg,values[i]))return (int)i;
    return -1;
}

static int set_grain_seed(const char *original,const char *digits)
{
    for(const char *p=digits;*p;++p)if(*p<'0'||*p>'9')return usage(stderr);
    errno=0;
    uintmax_t seed=strtoumax(digits,NULL,10);
    if(errno||seed<2||seed>UINT32_MAX)return usage(stderr);
    FilmFrame frame={0};
    FilmStatus status=film_frame_read(original,&frame);
    if(status==FILM_OK&&frame.source.format!=FILM_RAW10_RGGB)status=FILM_UNSUPPORTED;
    if(status==FILM_OK)status=film_grain_seed_create(original,film_roll_frame_crc(&frame),(uint32_t)seed);
    film_frame_free(&frame);
    if(status==FILM_OK)printf("Saved per-photo grain seed %" PRIuMAX "\n",seed);
    else fprintf(stderr,"create grain seed record: %s\n",film_status_name(status));
    return status==FILM_OK?0:1;
}

static const char *const modes[]={"off","shot-wb","shot-wb-ccm","trial","auto"};
static const unsigned ids[]={0,FILM_SHOT_WB_ONLY,FILM_REGISTER_WB,FILM_CCM_TRIAL,FILM_AUTO_BALANCE};

typedef struct {
    bool shadows, midtones, highlights, shoulder;
} CurveOverrides;

typedef struct {
    CurveOverrides overrides;
    FilmDarkroomPreset preset;
    FilmRawIsp raw;
    FilmLut lut;
    FilmGrainProfile grain;
    FilmDarkroomBake bake;
    const char *isp_label;
    bool explicit_profile, recover_highlights, stage_report;
} DevelopPlan;

static const char *basename_of(const char *path)
{
    const char *slash=strrchr(path,'/');
    return slash?slash+1:path;
}

static char *beside(const char *directory,const char *original,const char *extension)
{
    const char *base=basename_of(original);
    size_t n=strlen(base),d=strlen(directory),e=strlen(extension);
    if(n>4&&(!strcasecmp(base+n-4,".DNG")||!strcasecmp(base+n-4,".F3S")))n-=4;
    if(!n||n>255||!strcmp(base,".")||!strcmp(base,"..")||d>4096)return NULL;
    char *out=malloc(d+n+e+2);
    if(out)snprintf(out,d+n+e+2,"%s/%.*s%s",directory,(int)n,base,extension);
    return out;
}

static FilmStatus plan_load(DevelopPlan *plan,const char *profile_path,const char *lut_path,
                            const char *grain_path,bool bake_lut,const char *bake_dir,const char **phase)
{
    const FilmDarkroomPreset *preset=&plan->preset;
    FilmStatus status=FILM_OK;
    if(profile_path){
        *phase="load F3ISP profile";
        FILE *file=fopen(profile_path,"r");
        status=file?film_raw_profile_load(file,&plan->raw):FILM_IO;
        if(file&&fclose(file)&&status==FILM_OK)status=FILM_IO;
    }
    if(status==FILM_OK&&lut_path&&preset->recipe.profile.strength>0){
        *phase="load CUBE and adapter";
        unsigned line=0;
        status=film_lut_load_path(lut_path,&plan->lut,&line);
        if(status!=FILM_OK&&line)fprintf(stderr,"%s:%u\n",lut_path,line);
    }
    if(status==FILM_OK&&plan->lut.samples&&(bake_lut||bake_dir)){
        bool hit=false;
        FilmStatus baked=bake_dir?film_lut_cache_blend(&plan->lut,&preset->recipe.profile,bake_dir,&hit):
            film_lut_bake_blend(&plan->lut,&preset->recipe.profile);
        if(baked==FILM_OK)fprintf(plan->stage_report?stderr:stdout,"LUT bake: %s\n",hit?"cache hit":"built");
        else fprintf(stderr,"LUT bake: live fallback (%s)\n",film_status_name(baked));
    }
    if(status==FILM_OK&&preset->recipe.grain_amount>0){
        *phase="load F3G grain profile";
        FILE *file=fopen(grain_path,"r");
        status=file?film_grain_profile_load(file,&plan->grain):FILM_IO;
        if(file&&fclose(file)&&status==FILM_OK)status=FILM_IO;
    }
    if(status==FILM_OK){
        *phase="bake creative WB and fixed RAW curve";
        status=film_darkroom_bake(preset,&plan->bake);
    }
    return status;
}

/* Stable comparison across endianness, not a cryptographic identifier. */
#define STAGE_HASH_INIT UINT64_C(14695981039346656037)
typedef struct { uint64_t value; bool valid; } StageDigest;
typedef struct {
    bool raw;
    uint32_t binding;
    unsigned gr,gb,white;
    bool wb,ccm;
    StageDigest scene,canvas,rgb,jpeg;
} StageReport;

_Static_assert(sizeof(float)==4&&FLT_RADIX==2&&FLT_MANT_DIG==24,"stage hashes require binary32");

static uint64_t stage_bytes(uint64_t hash,const uint8_t *p,size_t n)
{
    for(size_t i=0;i<n;++i)hash=(hash^p[i])*UINT64_C(1099511628211);
    return hash;
}

static uint64_t stage_word(uint64_t hash,uint32_t word,unsigned bytes)
{
    for(unsigned i=0;i<bytes;++i){
        hash=(hash^(uint8_t)word)*UINT64_C(1099511628211);
        word>>=8;
    }
    return hash;
}

static uint64_t stage_shape(unsigned width,unsigned height)
{
    return stage_word(stage_word(STAGE_HASH_INIT,width,4),height,4);
}

static StageDigest stage_scene(const FilmRawScene *scene)
{
    uint64_t hash=stage_shape(scene->width,scene->height);
    size_t count=(size_t)scene->width*scene->height;
    for(size_t i=0;i<count;++i){
        const float rgb[]={scene->pixels[i].r,scene->pixels[i].g,scene->pixels[i].b};
        for(unsigned c=0;c<3;++c){
            uint32_t word;memcpy(&word,rgb+c,4);
            hash=stage_word(hash,word,4);
        }
    }
    return (StageDigest){hash,true};
}

static void stage_canvas(const FilmDevelopCanvas *canvas,void *context)
{
    StageReport *report=context;
    uint64_t hash=stage_shape(canvas->width,canvas->height);
    size_t channels=(size_t)canvas->width*canvas->height*3;
    for(size_t i=0;i<channels;++i)hash=stage_word(hash,canvas->pixels[i],2);
    report->canvas=(StageDigest){hash,true};
}

static StageDigest stage_file(const char *path)
{
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return (StageDigest){0};
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);return (StageDigest){0};}
    FILE *f=fdopen(fd,"rb");
    if(!f){close(fd);return (StageDigest){0};}
    uint64_t hash=STAGE_HASH_INIT;
    uint8_t block[4096];size_t n;
    while((n=fread(block,1,sizeof block,f)))hash=stage_bytes(hash,block,n);
    bool ok=feof(f)!=0&&!ferror(f);
    if(fclose(f))ok=false;
    return (StageDigest){hash,ok};
}

static void print_digest(const char *label,StageDigest digest)
{
    printf(",\"%s\":",label);
    if(digest.valid)printf("\"%016" PRIx64 "\"",digest.value);else fputs("null",stdout);
}

static bool stage_emit(unsigned index,const char *isp,FilmStatus status,const StageReport *r)
{
    printf("{\"version\":1,\"index\":%u,\"isp\":\"%s\",\"status\":\"%s\"",
           index,isp,film_status_name(status));
    if(r->raw)printf(",\"raw_crc32\":\"%08" PRIx32 "\",\"green_core\":[%u,%u],\"white\":%u"
                     ",\"shot_wb\":%s,\"shot_ccm\":%s",
        r->binding,r->gr,r->gb,r->white,r->wb?"true":"false",r->ccm?"true":"false");
    else fputs(",\"raw_crc32\":null",stdout);
    print_digest("scene_f32",r->scene);print_digest("canvas_rgb16",r->canvas);
    print_digest("output_rgb24",r->rgb);print_digest("jpeg",r->jpeg);
    puts("}");
    return fflush(stdout)==0&&!ferror(stdout);
}

static FilmStatus render(const DevelopPlan *plan,const char *original,const char *output,
                         const char *preview,FilmRawGradeScratch *scratch,unsigned index)
{
    const FilmDarkroomPreset *preset=&plan->preset;
    FilmFrame frame={0};
    FilmRawScene scene={0};
    FilmDarkroom room={0};
    FilmDevelopOptions options={0};
    StageReport report={0};
    uint32_t source_crc=0;
    const char *phase="read 3DS RAW DNG";
    FilmStatus status=film_frame_read(original,&frame);
    if(status==FILM_OK&&frame.source.format!=FILM_RAW10_RGGB)status=FILM_UNSUPPORTED;
    if(status==FILM_OK&&(plan->stage_report||preview||preset->recipe.grain_amount>0))
        source_crc=film_roll_frame_crc(&frame);
    if(status==FILM_OK&&plan->stage_report)
        report=(StageReport){.raw=true,.binding=source_crc,.gr=frame.exposure_words[2],
            .gb=frame.exposure_words[5],.white=frame.raw_white?frame.raw_white:1023,
            .wb=film_shot_wb_valid(frame.shot_wb),.ccm=film_shot_ccm_valid(frame.shot_ccm)};
    if(status==FILM_OK&&plan->explicit_profile){
        phase="develop RAW with explicit profile";
        FilmDevelopOptions capture={.raw_isp=&plan->raw,.raw_denoise=preset->chroma_denoise,
            .raw_recover_highlights=plan->recover_highlights};
        status=film_raw_frame_scene(&frame,&capture,&scene);
    }else if(status==FILM_OK)
        status=film_darkroom_build_raw_scene(&frame,preset->raw_calibration,preset->chroma_denoise,
            plan->recover_highlights,&scene,&phase);

    if(status==FILM_OK&&plan->stage_report)report.scene=stage_scene(&scene);
    FilmExposureMatrix reference=film_exposure_matrix_default();
    if(status==FILM_OK&&preview){
        phase="bind pre-shutter preview to RAW CRC";
        status=film_gray_pair_reference(preview,source_crc,&reference);
        if(status==FILM_OK){
            phase="fit approximate pre-shutter brightness";
            status=film_exposure_matrix_fit(&reference,&scene);
        }
    }
    if(status==FILM_OK){
        phase="resolve creative exposure and output recipe";
        status=film_darkroom_prepare(preset,&scene,preview?&reference:NULL,&frame.recipe,&options);
    }
    if(status==FILM_OK){
        film_darkroom_use_bake(&plan->bake,&options);
        options.raw_grade_scratch=scratch;
    }
    if(status==FILM_OK&&preview){
        options.curve_cache=NULL;
        if(preset->shot_curve_mode!=1)status=film_exposure_curve_apply(&reference.shot,&frame.recipe,&options);
        if(status==FILM_OK){
            /* The fitted curve supplies defaults. Explicit zero is an override too. */
            if(plan->overrides.shadows)options.raw_shadows=preset->raw_shadows;
            if(plan->overrides.midtones)options.raw_midtones=preset->raw_midtones;
            if(plan->overrides.highlights)options.raw_highlights=preset->raw_highlights;
            if(plan->overrides.shoulder)options.raw_shoulder=preset->raw_shoulder;
            options.raw_local=preset->raw_local;
            options.meter_ev=reference.shot.ev;
            frame.recipe.input_tone.value[FILM_TONE_EV]=preset->recipe.input_tone.value[FILM_TONE_EV];
        }
    }
    if(status==FILM_OK&&preset->recipe.grain_amount>0){
        options.grain_profile=&plan->grain;
        options.grain_renderer=film_grain_layered_texture;
        phase="read grain seed record";
        status=film_grain_seed_resolve(original,source_crc,0,frame.recipe.grain_seed,&frame.recipe.grain_seed);
    }
    if(status==FILM_OK){
        status=film_darkroom_render_output_observed(&room,&frame,&scene,
            plan->lut.samples?&plan->lut:NULL,&options,plan->stage_report?stage_canvas:NULL,&report);
        if(status!=FILM_OK)phase=room.failure_phase;
    }
    if(status==FILM_OK){
        unsigned width=room.preview.width,height=room.preview.height;
        if(plan->stage_report)report.rgb=(StageDigest){stage_bytes(stage_shape(width,height),
            room.preview.pixels,(size_t)width*height*3),true};
        phase="publish new JPEG";
        status=film_darkroom_finish(&room,true,output);
        if(status==FILM_OK&&plan->stage_report){
            report.jpeg=stage_file(output);
            if(!report.jpeg.valid){status=FILM_IO;phase="hash published JPEG";}
        }else if(status==FILM_OK)
            printf("%ux%u JPEG; ISP=%s; meter=%+.4f EV; creative=%+.4f EV%s\n",width,height,
                plan->isp_label,(double)options.meter_ev,(double)preset->recipe.input_tone.value[FILM_TONE_EV],
                preview?"; paired preview (approx)":"");
    }
    if(status!=FILM_OK)fprintf(stderr,"%s: %s: %s\n",original,phase?phase:"darkroom",film_status_name(status));
    if(plan->stage_report&&!stage_emit(index,plan->isp_label,status,&report)){
        fprintf(stderr,"%s: write stage report: io\n",original);
        if(status==FILM_OK)status=FILM_IO;
    }
    film_darkroom_discard(&room);
    film_raw_scene_free(&scene);
    film_frame_free(&frame);
    return status;
}

/* Signal handler only records intent. Complete the current atomic JPEG
 * publish (if any), then leave remaining originals and outputs untouched. */
static volatile sig_atomic_t batch_signal;

static void request_batch_stop(int signal_number)
{
    batch_signal=signal_number;
}

static bool setup_batch_signals(void)
{
    struct sigaction action={.sa_handler=request_batch_stop,.sa_flags=SA_RESTART};
    if(sigemptyset(&action.sa_mask))return false;
    return sigaction(SIGINT,&action,NULL)==0&&sigaction(SIGTERM,&action,NULL)==0;
}

static int order_paths(const void *a,const void *b)
{ return strcasecmp(*(char *const *)a,*(char *const *)b); }

static int batch(const DevelopPlan *plan,const char *directory,const char *preview_dir,int n,char **paths)
{
    struct stat st;
    if(stat(directory,&st)||!S_ISDIR(st.st_mode)){
        fprintf(stderr,"batch output is not an existing directory: %s\n",directory);
        return 1;
    }
    char **out=calloc((size_t)n,sizeof *out),**sorted=calloc((size_t)n,sizeof *sorted);
    int done=0;FilmRawGradeScratch scratch={0};
    bool valid=out&&sorted;
    for(int i=0;valid&&i<n;i++)valid=(sorted[i]=out[i]=beside(directory,paths[i],".JPG"))!=NULL;
    if(valid){
        qsort(sorted,(size_t)n,sizeof *sorted,order_paths);
        for(int i=1;i<n;++i)if(!strcasecmp(sorted[i-1],sorted[i])){
            fprintf(stderr,"duplicate batch output: %s\n",sorted[i]);
            valid=false;break;
        }
    }else fprintf(stderr,"invalid batch output filename or insufficient memory\n");
    for(int i=0;valid&&!batch_signal&&i<n;++i){
        char *paired=preview_dir?beside(preview_dir,paths[i],".F3Y"):NULL;
        if(preview_dir&&!paired){
            fprintf(stderr,"%s: invalid paired preview path\n",paths[i]);
            if(plan->stage_report)stage_emit((unsigned)i+1,plan->isp_label,FILM_INVALID,&(StageReport){0});
        }else if(render(plan,paths[i],out[i],paired,&scratch,(unsigned)i+1)==FILM_OK)++done;
        free(paired);
    }
    if(out)for(int i=0;i<n;++i)free(out[i]);
    film_raw_grade_scratch_free(&scratch);
    free(out);free(sorted);
    if(batch_signal){
        fprintf(plan->stage_report?stderr:stdout,"Batch stopped: %d/%d JPEGs saved\n",done,n);
        return 128+(int)batch_signal;
    }
    if(valid)fprintf(plan->stage_report?stderr:stdout,"Batch: %d/%d JPEGs saved\n",done,n);
    return done==n?0:1;
}

/* Reject non-preset files and symlinks at either name before asking the
 * two-slot writer to retire an old slot. CRC recovery of recognisable
 * records remains the device writer's job. */
static FilmStatus check_preset_destination(const char *dst)
{
    size_t n=strlen(dst);
    if(n<=5||strcasecmp(dst+n-5,".F3DP"))return FILM_INVALID;
    char backup[512];
    int len=snprintf(backup,sizeof backup,"%s.bak",dst);
    if(len<0||(size_t)len>=sizeof backup)return FILM_INVALID;
    const char *slots[]={dst,backup};
    bool any=false;
    for(unsigned i=0;i<2;++i){
        struct stat info;
        if(lstat(slots[i],&info)){
            if(errno==ENOENT)continue;
            return FILM_IO;
        }
        any=true;
        if(!S_ISREG(info.st_mode))return FILM_STATE;
        FILE *file=fopen(slots[i],"rb");
        if(!file)return FILM_IO;
        char marker[4];
        bool signature=fread(marker,1,sizeof marker,file)==sizeof marker&&!memcmp(marker,"F3DP",4);
        bool io=ferror(file);
        if(fclose(file)||io)return FILM_IO;
        if(!signature)return FILM_STATE;
    }
    if(any){
        FilmDarkroomPreset previous;
        return film_darkroom_preset_read_required(dst,&previous);
    }
    return FILM_OK;
}

static bool toggle(const char *arg)
{
    return !strcmp(arg,"--halation")||!strcmp(arg,"--grain-noise-budget")||
        !strcmp(arg,"--recover-highlights")||!strcmp(arg,"--meter")||!strcmp(arg,"--bake-lut")||!strcmp(arg,"--stage-report");
}

int main(int argc,char **argv)
{
    if(argc==2&&!strcmp(argv[1],"--help"))return usage(stdout);
    if(argc>1&&!strcmp(argv[1],"--set-grain-seed"))return argc==4?set_grain_seed(argv[2],argv[3]):usage(stderr);
    if(argc<3)return usage(stderr);
    bool save=!strcmp(argv[1],"--save-preset"),many=!strcmp(argv[1],"--batch");
    static const char *const aspects[]={"4:3","3:2","1:1","16:9"};
    static const char *const scales[]={"1","1.5","2"};
    const char *lut_path=NULL,*profile_path=NULL,*grain_path=NULL,*preview_path=NULL,*preview_dir=NULL,*preset_path=NULL;
    const char *bake_dir=NULL;
    bool explicit_isp=false,recover_highlights=false,bake_lut=false,stage_report=false;
    CurveOverrides overrides={0};
    FilmDarkroomPreset preset=film_darkroom_preset_default();
    int isp=0,end=argc;
    for(int i=3;i<argc;++i){
        const char *option=argv[i];
        if(!strcmp(option,"--")){end=i;break;}
        if(toggle(option))continue;
        if(++i==argc)return usage(stderr);
        if(!strcmp(option,"--preset")){
            if(preset_path)return usage(stderr);
            preset_path=argv[i];
        }
    }
    if(many?(end>=argc-1):(end<argc))return usage(stderr);
    if(preset_path){
        FilmStatus status=film_darkroom_preset_read_required(preset_path,&preset);
        if(status!=FILM_OK){fprintf(stderr,"read F3DP preset %s: %s\n",preset_path,film_status_name(status));return 1;}
    }
    for(int i=3;i<end;i++){
        const char *opt=argv[i];
        if(!strcmp(opt,"--halation")){preset.halation=true;continue;}
        if(!strcmp(opt,"--grain-noise-budget")){preset.grain_noise_budget=true;continue;}
        if(!strcmp(opt,"--recover-highlights")){recover_highlights=true;continue;}
        if(!strcmp(opt,"--stage-report")){stage_report=true;continue;}
        if(!strcmp(opt,"--bake-lut")){bake_lut=true;continue;}
        if(!strcmp(opt,"--meter")){preset.shot_curve_mode=3;continue;}
        if(++i==end)return usage(stderr);
        const char *arg=argv[i];
        if(!strcmp(opt,"--isp")){
            isp=choice(arg,modes,sizeof modes/sizeof modes[0]);
            if(isp<0)return usage(stderr);
            explicit_isp=true;
            preset.raw_calibration=ids[isp];
        }else if(!strcmp(opt,"--preset"))continue;
        else if(!strcmp(opt,"--raw-profile"))profile_path=arg;
        else if(!strcmp(opt,"--lut"))lut_path=arg;
        else if(!strcmp(opt,"--lut-bake-dir"))bake_dir=arg;
        else if(!strcmp(opt,"--lut-strength")){
            float strength;
            if(!number(arg,&strength)||strength<0||strength>1)return usage(stderr);
            preset.recipe.profile.strength=strength;
        }
        else if(!strcmp(opt,"--match-preview"))preview_path=arg;
        else if(!strcmp(opt,"--preview-dir"))preview_dir=arg;
        else if(!strcmp(opt,"--grain-profile"))grain_path=arg;
        else if(!strcmp(opt,"--sharpness")){
            float value;
            if(!number(arg,&value)||value < -5||value > 5||value!=truncf(value))return usage(stderr);
            preset.recipe.sharpness=(int)value;
        }else if(!strcmp(opt,"--grain")){
            if(!number(arg,&preset.recipe.grain_amount)||preset.recipe.grain_amount<0||preset.recipe.grain_amount>1)
                return usage(stderr);
        }
        else if(!strcmp(opt,"--ev")||!strcmp(opt,"--post-ev")){
            float ev;
            if(!number(arg,&ev)||ev!=film_tone_limit(FILM_TONE_EV,ev))return usage(stderr);
            FilmTone *stage=!strcmp(opt,"--ev")?&preset.recipe.input_tone:&preset.recipe.tone;
            stage->value[FILM_TONE_EV]=ev;
        }else if(!strcmp(opt,"--color")||!strncmp(opt,"--curve-",8)){
            float value;
            if(!number(arg,&value)||value < -1||value > 1)return usage(stderr);
            if(!strcmp(opt,"--color"))preset.recipe.tone.value[FILM_TONE_SATURATION]=value;
            else {
                const char *const names[]={"shadows","mid","high"};
                const FilmToneControl controls[]={FILM_TONE_SHADOWS,FILM_TONE_MID,FILM_TONE_HIGH};
                int index=choice(opt+8,names,sizeof names/sizeof names[0]);
                if(index<0)return usage(stderr);
                preset.recipe.output_tone.value[controls[index]]=value;
            }
        }else if(!strcmp(opt,"--raw-shadows")||!strcmp(opt,"--raw-mid")||
                 !strcmp(opt,"--raw-high")||!strcmp(opt,"--raw-shoulder")||!strcmp(opt,"--raw-local")){
            float value;
            if(!number(arg,&value)||value < -2.5f||value > 2.5f)return usage(stderr);
            if(!strcmp(opt,"--raw-shadows")){preset.raw_shadows=value;overrides.shadows=true;}
            else if(!strcmp(opt,"--raw-mid")){preset.raw_midtones=value;overrides.midtones=true;}
            else if(!strcmp(opt,"--raw-high")){preset.raw_highlights=value;overrides.highlights=true;}
            else if(!strcmp(opt,"--raw-local")){
                if(value<0||value>1)return usage(stderr);
                preset.raw_local=value;
            }
            else {
                if(value<0||value>.95f)return usage(stderr);
                preset.raw_shoulder=value;
                overrides.shoulder=true;
            }
        }else if(!strcmp(opt,"--denoise")){
            if(!number(arg,&preset.chroma_denoise)||preset.chroma_denoise<0||preset.chroma_denoise>1)
                return usage(stderr);
        }else if(!strcmp(opt,"--aspect")){
            int v=choice(arg,aspects,sizeof aspects/sizeof aspects[0]);
            if(v<0)return usage(stderr);
            preset.recipe.aspect=(FilmAspect)v;
        }else if(!strcmp(opt,"--scale")){
            int v=choice(arg,scales,sizeof scales/sizeof scales[0]);
            if(v<0)return usage(stderr);
            preset.recipe.scale=(FilmScale)v;
        }else return usage(stderr);
    }
    bool preview=preview_path||preview_dir;
    if((profile_path&&(explicit_isp||preset.raw_calibration))||(many&&preview_path)||
       (preview_path&&preview_dir)||(preview&&preset.shot_curve_mode==3)||
       (save&&(preview||profile_path||recover_highlights||grain_path||bake_dir||bake_lut||stage_report))||
       ((bake_dir||bake_lut)&&!lut_path)||(bake_dir&&bake_lut)||
       (!save&&preset.shot_curve_mode==1&&!preview)||
       (!save&&preset.recipe.grain_amount>0&&!grain_path))return usage(stderr);

    bool use_lut=lut_path&&(save||preset.recipe.lut_id[0]);
    if(use_lut){
        char key[64];
        if(film_lut_catalog_key(basename_of(lut_path),key)!=FILM_OK||
           (preset.recipe.lut_id[0]&&strcmp(preset.recipe.lut_id,key))){
            fprintf(stderr,"CUBE does not match the preset's LUT name\n");return 1;
        }
        strcpy(preset.recipe.lut_id,key);
    }
    if(save){
        FilmPresetWriteDetail detail={.preset_write_stage="destination"};
        FilmStatus status=check_preset_destination(argv[2]);
        if(status==FILM_OK&&lut_path){
            FilmLut check={0};
            detail.preset_write_stage="verify LUT";
            status=film_lut_load_path(lut_path,&check,NULL);
            film_lut_free(&check);
        }
        if(status==FILM_OK)status=film_darkroom_preset_write(argv[2],&preset,&detail);
        if(status!=FILM_OK)fprintf(stderr,"save F3DP preset (%s): %s\n",
            detail.preset_write_stage?detail.preset_write_stage:"write",film_status_name(status));
        else printf("Saved F3DP preset %s\n",argv[2]);
        return status==FILM_OK?0:1;
    }
    if(preset.recipe.lut_id[0]&&preset.recipe.profile.strength>0&&!lut_path){
        fprintf(stderr,"load CUBE: preset requires --lut for %s\n",preset.recipe.lut_id);
        return 1;
    }
    if(preset.grain_gpu)fprintf(stderr,"3DS GPU preset: using the explicit host CPU renderer\n");
    isp=0;
    while((size_t)isp+1<sizeof ids/sizeof ids[0]&&ids[isp]!=preset.raw_calibration)++isp;
    DevelopPlan plan={.overrides=overrides,.preset=preset,.explicit_profile=!!profile_path,
        .recover_highlights=recover_highlights,.stage_report=stage_report,.isp_label=profile_path?"explicit-profile":modes[isp]};
    if(many&&!setup_batch_signals()){
        fprintf(stderr,"install batch stop handlers: %s\n",strerror(errno));
        return 1;
    }
    const char *phase="load batch resources";
    FilmStatus status=plan_load(&plan,profile_path,lut_path,grain_path,bake_lut,bake_dir,&phase);
    int exit_code=1;
    if(status!=FILM_OK)fprintf(stderr,"%s: %s\n",phase,film_status_name(status));
    else if(many)exit_code=batch(&plan,argv[2],preview_dir,argc-end-1,argv+end+1);
    else {
        char *paired=preview_dir?beside(preview_dir,argv[1],".F3Y"):NULL;
        if(preview_dir&&!paired)fprintf(stderr,"invalid paired preview path\n");
        else exit_code=render(&plan,argv[1],argv[2],paired?paired:preview_path,NULL,1)==FILM_OK?0:1;
        free(paired);
    }
    film_lut_free(&plan.lut);
    return exit_code;
}
