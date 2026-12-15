#include "pica_suite.h"
/* Citro3D checks type on units 1 and 2 before storing the pointer.
 * The preview texture outlives the entire lab and remains valid until Fini. */
static void p_restore_units(void)
{
    C3D_TexBind(0,NULL);
    C3D_TexBind(1,&app.texture);
    C3D_TexBind(2,&app.texture);
}
static bool p_progress(const char *name,unsigned done,unsigned total)
{
    if(!aptMainLoop())return false;
    hidScanInput();
    if(hidKeysDown()&KEY_B)return false;
    if(name){
        C2D_Prepare();
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,GPU_ONE,GPU_ZERO);
        p_restore_units();
        snprintf(app.probe_rows[0],72,"%s   %u/%u",name,done,total);
        strcpy(app.probe_rows[1],"CPU / PICA    B: stop");
        draw(lab_top,lab_bottom);
    }
    return true;
}
static void pica_probe(const char *source,C3D_RenderTarget *top,C3D_RenderTarget *bottom)
{
    if(!source||strcmp(source,"film-pica-suite/v1")||!film_runtime_source_valid(source))return;
    app.probe_title="PICA LAB";
    memset(app.probe_rows,0,sizeof app.probe_rows);
    char *msg=app.probe_rows[0];
    if(!app.darkroom_ready||app.roll_preview_format!=FILM_RAW10_RGGB||app.decoded.id!=app.darkroom_id){
        strcpy(msg,"Preview RAW with A first");return;
    }
    char dir[112],path[144];
    snprintf(dir,sizeof dir,ROOT "debug/PICA/%llu",(unsigned long long)osGetTime());
    strcpy(msg,"SD directory error");
    if(mkdir(ROOT "debug",0777)&&errno!=EEXIST)return;
    if(mkdir(ROOT "debug/PICA",0777)&&errno!=EEXIST)return;
    if(mkdir(dir,0777))return;
    film_darkroom_discard(&app.room);
    film_3ds_develop_release();
    lab_top=top;lab_bottom=bottom;
    FilmFrame frame={0};
    FilmRawScene scene={0};
    FilmLut lut={0};
    FilmStatus s=film_roll_open_original(ROLLS, PREVIEWS, app.darkroom_id,&frame,&(FilmRollPair){0});
    snprintf(path,sizeof path,"%s/input.dng",dir);
    FilmStatus saved=s==FILM_OK?film_dng_write("film-dng-write/v1",path,&frame):s;
    if(s==FILM_OK)s=film_raw_frame_scene(&frame,NULL,&scene);
    film_frame_free(&frame);
    for(unsigned i=0;i<app.look_catalog.count;i++)
        if(!strcasecmp(app.look_catalog.looks[i].name,"01 Classic Chrome.cube")&&
           film_lut_catalog_load(&app.look_catalog.looks[i],&lut,app.log)==FILM_OK)break;
    snprintf(app.probe_rows[2],72,"RAW %s  DNG %s",film_status_name(s),film_status_name(saved));
    s=p_device(source,dir,&scene,&lut,p_restore_units,p_progress);
    film_lut_free(&lut);
    film_raw_scene_free(&scene);
    lab_top=lab_bottom=NULL;
    snprintf(msg,72,"PICA %s",film_status_name(saved==FILM_OK?s:saved));
    strcpy(app.probe_rows[1],"SD: /3ds/Film3DS/debug/PICA/");
}
