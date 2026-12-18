/* Headless Film3DS darkroom: develop a real DNG using the shared production engine. */
#include "darkroom.h"
#include "layered_grain.h"
#include "gray_capture.h"
#include "roll.h"
#include "raw_darkroom.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int usage(FILE *out)
{
    fputs("Usage: film-darkroom INPUT.DNG NEW.JPG [--isp off|shot-wb|shot-wb-ccm|trial|auto]\n"
          "       [--raw-profile FILE.f3isp] [--meter | --match-preview FILE.F3Y] [--ev EV] [--denoise 0..1]\n"
          "       [--post-ev EV] [--color -1..1] [--curve-shadows -1..1]\n"
          "       [--curve-mid -1..1] [--curve-high -1..1] [--halation] [--sharpness -5..5]\n"
          "       [--lut FILE.cube] [--aspect 4:3|3:2|1:1|16:9] [--scale 1|1.5|2]\n"
          "       [--grain 0..1 --grain-profile FILE.f3g] [--grain-noise-budget] [--recover-highlights]\n"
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

int main(int argc,char **argv)
{
    if(argc==2&&!strcmp(argv[1],"--help"))return usage(stdout);
    if(argc>1&&!strcmp(argv[1],"--set-grain-seed"))return argc==4?set_grain_seed(argv[2],argv[3]):usage(stderr);
    if(argc<3)return usage(stderr);
    static const char *const modes[]={"off","shot-wb","shot-wb-ccm","trial","auto"};
    static const unsigned ids[]={0,FILM_SHOT_WB_ONLY,FILM_REGISTER_WB,FILM_CCM_TRIAL,FILM_AUTO_BALANCE};
    static const char *const aspects[]={"4:3","3:2","1:1","16:9"};
    static const char *const scales[]={"1","1.5","2"};
    const char *lut_path=NULL,*profile_path=NULL,*grain_path=NULL,*preview_path=NULL;
    bool explicit_isp=false,recover_highlights=false;
    FilmDarkroomPreset preset=film_darkroom_preset_default();
    int isp=0;
    for(int i=3;i<argc;i++){
        const char *opt=argv[i];
        if(!strcmp(opt,"--halation")){preset.halation=true;continue;}
        if(!strcmp(opt,"--grain-noise-budget")){preset.grain_noise_budget=true;continue;}
        if(!strcmp(opt,"--recover-highlights")){recover_highlights=true;continue;}
        if(!strcmp(opt,"--meter")){preset.shot_curve_mode=3;continue;}
        if(++i==argc)return usage(stderr);
        const char *arg=argv[i];
        if(!strcmp(opt,"--isp")){
            isp=choice(arg,modes,sizeof modes/sizeof modes[0]);
            if(isp<0)return usage(stderr);
            explicit_isp=true;
        }else if(!strcmp(opt,"--raw-profile"))profile_path=arg;
        else if(!strcmp(opt,"--lut"))lut_path=arg;
        else if(!strcmp(opt,"--match-preview"))preview_path=arg;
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
    if((explicit_isp&&profile_path)||(preset.recipe.grain_amount>0&&!grain_path)||
       (preview_path&&preset.shot_curve_mode))return usage(stderr);
    FilmFrame frame={0};
    FilmRawScene scene={0};
    FilmDarkroom room={0};
    FilmLut lut={0};
    FilmGrainProfile grain_profile={0};
    FilmDevelopOptions options={0};
    const char *phase="read 3DS RAW DNG";
    FilmStatus status=film_frame_read(argv[1],&frame);
    if(status==FILM_OK&&frame.source.format!=FILM_RAW10_RGGB)status=FILM_UNSUPPORTED;
    if(status==FILM_OK&&profile_path){
        phase="load F3ISP profile";
        FilmRawIsp raw;
        FILE *file=fopen(profile_path,"r");
        status=file?film_raw_profile_load(file,&raw):FILM_IO;
        if(file&&fclose(file)&&status==FILM_OK)status=FILM_IO;
        if(status==FILM_OK){
            phase="develop RAW with explicit profile";
            FilmDevelopOptions capture={.raw_isp=&raw,.raw_denoise=preset.chroma_denoise,.raw_recover_highlights=recover_highlights};
            status=film_raw_frame_scene(&frame,&capture,&scene);
        }
    }else if(status==FILM_OK)
        status=film_darkroom_build_raw_scene(&frame,ids[isp],preset.chroma_denoise,recover_highlights,&scene,&phase);

    if(status==FILM_OK&&lut_path){
        phase="load CUBE and adapter";
        unsigned line=0;
        status=film_lut_load_path(lut_path,&lut,&line);
        if(status!=FILM_OK&&line)fprintf(stderr,"%s:%u\n",lut_path,line);
    }
    if(status==FILM_OK){
        phase="resolve creative exposure and output recipe";
        status=film_darkroom_prepare(&preset,&scene,NULL,&frame.recipe,&options);
    }
    if(status==FILM_OK&&preview_path){
        FilmExposureMatrix reference=film_exposure_matrix_default();
        phase="bind pre-shutter preview to RAW CRC";
        status=film_gray_pair_reference(preview_path,film_roll_frame_crc(&frame),&reference);
        if(status==FILM_OK){
            phase="fit approximate pre-shutter brightness";
            status=film_exposure_matrix_fit(&reference,&scene);
        }
        if(status==FILM_OK){
            status=film_exposure_curve_apply(&reference.shot,&frame.recipe,&options);
            options.meter_ev=reference.shot.ev;
            frame.recipe.input_tone.value[FILM_TONE_EV]=preset.recipe.input_tone.value[FILM_TONE_EV];
        }
    }
    if(status==FILM_OK&&preset.recipe.grain_amount>0){
        phase="load F3G grain profile";
        FILE *file=fopen(grain_path,"r");
        status=file?film_grain_profile_load(file,&grain_profile):FILM_IO;
        if(file&&fclose(file)&&status==FILM_OK)status=FILM_IO;
        options.grain_profile=&grain_profile;
        options.grain_renderer=film_grain_layered_texture;
        if(status==FILM_OK){
            phase="read grain seed record";
            status=film_grain_seed_resolve(argv[1],film_roll_frame_crc(&frame),0,
                frame.recipe.grain_seed,&frame.recipe.grain_seed);
        }
    }
    if(status==FILM_OK){
        status=film_darkroom_render_output(&room,&frame,&scene,lut_path?&lut:NULL,&options);
        if(status!=FILM_OK)phase=room.failure_phase;
    }
    if(status==FILM_OK){
        unsigned width=room.preview.width,height=room.preview.height;
        phase="publish new JPEG";
        status=film_darkroom_finish(&room,true,argv[2]);
        if(status==FILM_OK)
            printf("%ux%u JPEG; ISP=%s; meter=%+.4f EV; creative=%+.4f EV%s\n",width,height,
                   profile_path?"explicit-profile":modes[isp],(double)options.meter_ev,
                   (double)preset.recipe.input_tone.value[FILM_TONE_EV],
                   preview_path?"; paired preview (approx)":"");
    }
    if(status!=FILM_OK)fprintf(stderr,"%s: %s\n",phase?phase:"darkroom",film_status_name(status));
    film_darkroom_discard(&room);
    film_lut_free(&lut);
    film_raw_scene_free(&scene);
    film_frame_free(&frame);
    return status==FILM_OK?0:1;
}
