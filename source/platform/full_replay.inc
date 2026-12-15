/* Reopen and verify the same original on every pass. No Roll writes. */
static void full_replay(const char *source,C3D_RenderTarget *top,C3D_RenderTarget *bottom)
{
    if(!source||strcmp(source,"film-full-replay/v1")||!film_runtime_source_valid(source))return;
    app.probe_title="DNG to JPEG";
    memset(app.probe_rows,0,sizeof app.probe_rows);
    char *msg=app.probe_rows[0];
    unsigned id=app.darkroom_id,look=film_lut_catalog_find(&app.look_catalog, app.settings.recipe.lut_id);
    if(!id||app.decoded.id!=id||app.darkroom_format!=FILM_RAW10_RGGB||!look){
        strcpy(msg,"Select LUT and preview DNG first");return;
    }
    char dir[112],path[160];
    snprintf(dir,sizeof dir,ROOT "debug/replay-%llu",(unsigned long long)osGetTime());
    strcpy(msg,"Cannot create replay log");
    if(mkdir(ROOT "debug",0777)&&errno!=EEXIST)return;
    if(mkdir(dir,0777))return;
    snprintf(path,sizeof path,"%s/replay.csv",dir);
    FILE *log=fopen(path,"w");
    if(!log)return;
    film_darkroom_discard(&app.room);
    FilmDarkroomPreset preset=film_darkroom_preset_default();
    snprintf(preset.recipe.lut_id,sizeof preset.recipe.lut_id,"%s",app.look_catalog.looks[look-1].key);
    preset.recipe.profile.strength=1;
    preset.recipe.scale=FILM_NATIVE;
    preset.raw_calibration=0;
    preset.shot_curve_mode=0;
    bool ok=fputs("source,id,pass,grain,pair,gpu,seed,lut_crc,raw_crc,rgb_crc,tiles,decode_us,render_us,jpeg_us,total_us,linear_free,vram_free,status\n",log)>=0;
    for(unsigned i=0;i<12 && ok;i++){
        if(!aptMainLoop()){ok=false;break;}
        hidScanInput();
        if(hidKeysDown()&KEY_B){ok=false;break;}
        unsigned pair=(i%6)/2,gpu=(i^pair)&1u;
        snprintf(msg,72,"%u/12 %s   B stop",i+1,gpu?"GPU":"CPU");
        draw(top,bottom);
        preset.recipe.grain_amount=i>=6?.35f:0;
        preset.recipe.grain_seed=0x31415926u;
        preset.grain_gpu=gpu;
        snprintf(path,sizeof path,"%s/%02u.jpg",dir,i);
        film_lut_free(&app.preview_lut);
        app.preview_lut_key[0]=0;
        FilmFrame frame={0};
        FilmRawScene scene={0};
        FilmDarkroom room={0};
        FilmGpuOutputTiming t={0};
        unsigned calibration=0;
        uint64_t a=shutter_ticks();
        FilmStatus s=film_roll_open_original(ROLLS, PREVIEWS, id,&frame,&(FilmRollPair){0});
        if(s==FILM_OK)s=film_raw_frame_scene(&frame,NULL,&scene);
        uint64_t b=shutter_ticks();
        if(s==FILM_OK)s=render_darkroom(&room,id,FILM_RAW10_RGGB,&scene,&calibration,&preset,NULL,preset_curve(app.roll_preset),true,&t);
        if(s==FILM_OK && gpu && !t.tiles)s=FILM_STATE;
        uint64_t c=shutter_ticks();
        if(s==FILM_OK)s=film_jpeg_write_darkroom(path,&room.preview);
        uint64_t d=shutter_ticks();
        uint32_t raw=s==FILM_OK?film_roll_source_crc(&frame.source):0;
        uint32_t rgb=s==FILM_OK?film_roll_source_crc(&room.preview):0;
        ok=fprintf(log,"%s,%u,%u,%u,%u,%u,%lu,%lu,%lu,%lu,%u,%lld,%lld,%lld,%lld,%u,%u,%d\n",
            source,id,i,i>=6,pair,gpu,(unsigned long)film_grain_seed(preset.recipe.grain_seed,raw,id),
            (unsigned long)app.preview_lut.source_crc32,(unsigned long)raw,(unsigned long)rgb,t.tiles,
            (long long)shutter_elapsed_us(a,b),(long long)shutter_elapsed_us(b,c),
            (long long)shutter_elapsed_us(c,d),(long long)shutter_elapsed_us(a,d),
            (unsigned)linearSpaceFree(),(unsigned)vramSpaceFree(),s)>0 && !fflush(log)&&s==FILM_OK;
        film_frame_free(&frame);
        film_raw_scene_free(&scene);
        film_darkroom_discard(&room);
    }
    if(fclose(log))ok=false;
    strcpy(msg,ok?"12 exports saved in debug":"Stopped / incomplete replay");
}
