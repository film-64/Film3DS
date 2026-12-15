#include "gpu_cost.h"
#include "render_lab.h"
/* Probe build only. Same resident scene and production renderer for each pair. */
static bool cost_sample(const char *dir,const char *name,unsigned gpu,const FilmImage *image)
{
    char path[192];
    snprintf(path,sizeof path,"%s/%s_%s.ppm",dir,name,gpu?"gpu":"cpu");
    FILE *f=fopen(path,"wb");
    if(!f)return false;
    size_t bytes=(size_t)image->width*image->height*3;
    bool ok=fprintf(f,"P6\n%u %u\n255\n",image->width,image->height)>0 &&
            fwrite(image->pixels,1,bytes,f)==bytes;
    return fclose(f)==0 && ok;
}

static uint64_t cost_us(uint64_t ticks)
{
    return ticks*UINT64_C(1000000)/SYSCLOCK_ARM11;
}

#include "color_lab_3ds.inc"

static void gpu_cost_probe(const char *source,C3D_RenderTarget *top,C3D_RenderTarget *bottom)
{
    if(!source || strcmp(source,"film-darkroom-gpu-cost/v1") || !film_runtime_source_valid(source))return;
    if(!film_runtime_source_valid("film-darkroom-comparison/v1") ||
       !film_runtime_source_valid("film-gpu-combiner-lab/v1"))return;
    app.probe_title="RENDER LAB   /   Color + GPU";
    memset(app.probe_rows,0,sizeof app.probe_rows);
    char *msg=app.probe_rows[0];
    if(!app.darkroom_ready || app.darkroom_format!=FILM_RAW10_RGGB ||
       app.decoded.id!=app.darkroom_id || !app.decoded.scene.pixels){
        strcpy(msg,"Preview a RAW with A first");return;
    }
    char dir[112],path[144];
    snprintf(dir,sizeof dir,ROOT "debug/GPU/%llu",(unsigned long long)osGetTime());
    strcpy(msg,"Cannot create GPU report");
    if(mkdir(ROOT "debug",0777)&&errno!=EEXIST)return;
    if(mkdir(ROOT "debug/GPU",0777)&&errno!=EEXIST)return;
    if(mkdir(dir,0777))return;
    film_darkroom_discard(&app.room);
    lab_top=top;lab_bottom=bottom;
    FilmRenderLab lab={.dir=dir,.now_us=lab_now,.next=lab_next};
    FilmRawScene neutral={0};
    FilmStatus colors=lab_colors(&lab,&neutral);
    FilmRawScene *input=app.decoded.calibration?&neutral:&app.decoded.scene;
    lab_top=lab_bottom=NULL;
    if(lab.cancelled || !input->pixels){
        strcpy(msg,lab.cancelled?"Stopped during color tests":"No uncalibrated RAW available");
        film_raw_scene_free(&neutral);return;
    }
    snprintf(app.probe_rows[2],72,"Color %u/133  failed %u  %s",lab.done,lab.failed,film_status_name(colors));
    strcpy(msg,"Cannot open timing.csv");
    snprintf(path,sizeof path,"%s/timing.csv",dir);
    FILE *f=fopen(path,"w");
    if(!f){film_raw_scene_free(&neutral);return;}
    bool io=fprintf(f,"case,pair,backend,status,id,width,height,render_us,output_us,prep_us,upload_us,submit_us,transfer_us,wait_us,layout_us,tiles,partitioned,linear_free,vram_free,sample,lut_strength,look_index,grain_kind,calibration,seed,ev,raw_mid,post_mid,amount,halation,denoise,shot_mode,hybrid_cpu_us\n")>0;
    static const struct { const char *name; FilmScale scale; bool half,grain,bicubic,no_lut; unsigned method; } plan[]={
        {"preview",FILM_NATIVE,true,true,false,false,FILM_LAB_NORMAL},
        {"native",FILM_NATIVE,false,false,false,false,FILM_LAB_NORMAL},
        {"scale150",FILM_150,false,false,false,false,FILM_LAB_NORMAL},
        {"scale200",FILM_200,false,false,false,false,FILM_LAB_NORMAL},
        {"tev",FILM_NATIVE,false,false,false,false,FILM_LAB_TEV},
        {"overlay",FILM_NATIVE,false,false,false,false,FILM_LAB_OVERLAY},
        {"hybrid",FILM_NATIVE,false,true,false,false,FILM_LAB_HYBRID},
        {"grain",FILM_NATIVE,false,true,false,false,FILM_LAB_NORMAL},
        {"mixed",FILM_NATIVE,false,true,true,false,FILM_LAB_NORMAL},
        {"no_lut",FILM_NATIVE,false,true,false,true,FILM_LAB_NORMAL},
    };
    char results[3][72]={{0}};
    unsigned failed=0,done=0;
    const unsigned runs=6*(sizeof plan/sizeof *plan);
    bool cancel=false;
    for(unsigned i=0;i<sizeof plan/sizeof *plan && !cancel;i++){
        uint64_t us[3][2]={{0}};
        FilmDarkroomPreset settings=film_darkroom_preset_default();
        unsigned selected=film_lut_catalog_find(&app.look_catalog, app.settings.recipe.lut_id);
        if(app.look_catalog.count)
            snprintf(settings.recipe.lut_id,sizeof settings.recipe.lut_id,"%s",app.look_catalog.looks[selected?selected-1:0].key);
        settings.recipe.scale=plan[i].scale;
        settings.recipe.filter=plan[i].bicubic?FILM_BICUBIC:FILM_BILINEAR;
        settings.recipe.sharpness=0;
        settings.recipe.grain_amount=plan[i].grain?.35f:0;
        if(plan[i].no_lut)settings.recipe.profile.strength=0;
        for(unsigned pass=0;pass<6;pass++){
            if(!aptMainLoop()){cancel=true;break;}
            hidScanInput();
            if(hidKeysDown()&KEY_B){cancel=true;break;}
            unsigned pair=pass/2,gpu=(pass^pair)&1u;
            settings.grain_gpu=gpu;
            snprintf(msg,72,"%s   %s   %u/3",plan[i].name,gpu?"GPU":"CPU",pair+1);
            snprintf(app.probe_rows[1],72,"%u/%u   %u failed   B: stop",done,runs,failed);
            draw(top,bottom);
            FilmDarkroom room={0};
            FilmGpuOutputTiming t={.lab_method=plan[i].method};
            unsigned calibration=0;
            uint64_t start=shutter_ticks();
            FilmStatus s=render_darkroom(&room,app.darkroom_id,FILM_RAW10_RGGB,input,
                &calibration,&settings,NULL,&app.curves[app.roll_preset],!plan[i].half,&t);
            uint64_t elapsed=cost_us(shutter_ticks()-start);
            unsigned linear=linearSpaceFree(),vram=vramSpaceFree();
            FilmImage *im=&room.preview;
            int sample=0;
            if(s==FILM_OK)us[pair][gpu]=elapsed;
            if(s!=FILM_OK)failed++;
            else if(pair==2)sample=cost_sample(dir,plan[i].name,gpu,im)?1:-1;
            if(sample<0)io=false;
            if(fprintf(f,"%s,%u,%s,%s,%u,%u,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%d,%u,%u,%d,%.3f,%u,%u,%u,%" PRIu32 ",%.5f,%.5f,%.5f,%.3f,%d,%.3f,%u,%" PRIu64 "\n",
                plan[i].name,pair+1,gpu?"gpu":"cpu",film_status_name(s),app.darkroom_id,im->width,im->height,
                elapsed,cost_us(t.output_ticks),cost_us(t.cpu_prepare_ticks),cost_us(t.upload_ticks),
                cost_us(t.submit_ticks),cost_us(t.transfer_ticks),cost_us(t.queue_wait_ticks),cost_us(t.layout_ticks),
                t.tiles,t.partitioned,linear,vram,sample,settings.recipe.lut_id[0]?settings.recipe.profile.strength:0.f,
                film_lut_catalog_find(&app.look_catalog, settings.recipe.lut_id),(unsigned)settings.grain,settings.raw_calibration,
                settings.recipe.grain_seed^(UINT32_C(0x9e3779b9)*app.darkroom_id),
                settings.recipe.input_tone.value[FILM_TONE_EV],settings.raw_midtones,
                settings.recipe.output_tone.value[FILM_TONE_MID],settings.recipe.grain_amount,
                settings.halation,settings.chroma_denoise,settings.shot_curve_mode,cost_us(t.hybrid_cpu_ticks))<0 || fflush(f))io=false;
            film_darkroom_discard(&room);
            done++;
        }
        int slot=i==0?0:i==3?1:!strcmp(plan[i].name,"grain")?2:-1;
        if(slot>=0){
            double ratio,saved;
            if(film_cost_summary(us,&ratio,&saved))
                snprintf(results[slot],72,"%s %.2fx  saved %+.1f ms",plan[i].name,ratio,saved);
            else snprintf(results[slot],72,"%s: incomplete",plan[i].name);
        }
    }
    film_raw_scene_free(&neutral);
    if(fclose(f))io=false;
    snprintf(msg,72,"%s  Runs %u/%u  fail %u",!io?"SD error":cancel?"Stopped":
             (failed||lab.failed||colors!=FILM_OK)?"Partial":"Done",done,runs,failed);
    strcpy(app.probe_rows[1],"SD: /3ds/Film3DS/debug/GPU/");
    memcpy(&app.probe_rows[3],results,sizeof results);
}
