/* Independent original-read boundary, never called inside timed GPU rendering. */
static uint64_t lab_now(void)
{
    uint64_t t=shutter_ticks();
    return (t/SYSCLOCK_ARM11)*1000000+cost_us(t%SYSCLOCK_ARM11);
}

static C3D_RenderTarget *lab_top,*lab_bottom;
static bool lab_next(const char *profile,const char *name)
{
    if(!aptMainLoop())return false;
    hidScanInput();
    if(hidKeysDown()&KEY_B)return false;
    snprintf(app.probe_rows[0],72,"Color / %s / %s",profile,name);
    strcpy(app.probe_rows[1],"7 profiles x 19 variations   B: stop");
    draw(lab_top,lab_bottom);
    return true;
}

static FilmStatus lab_colors(FilmRenderLab *lab,FilmRawScene *uncalibrated)
{
    FilmFrame frame={0};
    FilmStatus s=film_roll_open_original(ROLLS, PREVIEWS, app.darkroom_id,&frame,&(FilmRollPair){0});
    if(s!=FILM_OK)return s;
    FilmLut selected={0},fuji={0};
    unsigned n=film_lut_catalog_find(&app.look_catalog, app.settings.recipe.lut_id);
    if(app.look_catalog.count)film_lut_catalog_load(&app.look_catalog.looks[n?n-1:0],&selected,app.log);
    for(unsigned i=0;i<app.look_catalog.count;i++){
        if(strcasecmp(app.look_catalog.looks[i].name,"01 Classic Chrome.cube"))continue;
        if(film_lut_catalog_load(&app.look_catalog.looks[i],&fuji,app.log)==FILM_OK &&
           (!fuji.has_transfer || fuji.input!=FILM_FLOG2C || fuji.output!=FILM_REC709))film_lut_free(&fuji);
        break;
    }
    s=film_render_lab("film-darkroom-comparison/v1",lab,&frame,
        selected.samples?&selected:NULL,fuji.samples?&fuji:NULL);
    film_lut_free(&selected);
    film_lut_free(&fuji);
    if(!lab->cancelled && app.decoded.calibration){
        FilmStatus decode=film_raw_frame_scene(&frame,NULL,uncalibrated);
        if(decode!=FILM_OK)s=decode;
    }
    film_frame_free(&frame);
    return s;
}
