/* Host only. Emit the production scene and reference outputs, never a camera profile. */
#include "pica_suite.h"
#include "film_runtime_contract.h"
#include <stdlib.h>
#include <math.h>
#include <string.h>

static int replay(const FilmRawScene *scene, const FilmLut *lut)
{
    PTable table = {0};
    if (p_table("film-pica-suite/v1", STACK_SQRT, lut, &table) != FILM_OK) return 1;
    FilmRgb src[PN];
    uint8_t rgb[PN*3];
    int failed = 0;
    for (unsigned i=0; i<16 && !failed; i++) {
        p_input(scene,i%4,i/4,src);
        for (int fast=0; fast<2; fast++) {
            p_reference(STACK_SQRT,&table,src,rgb,fast);
            if (fwrite(rgb,1,sizeof rgb,stdout)!=sizeof rgb) failed=1;
        }
    }
    free(table.cube);
    return failed;
}

static int sweep(const FilmRawScene *scene, const FilmLut *lut)
{
    /* EV, RAW midtones, output midtones, saturation. Reuse the immutable scene. */
    static const float cases[][4] = {
        {0}, {-2}, {-1}, {1}, {2}, {3}, {4},
        {2,.5f}, {2,.5f,.6f}, {2,.5f,.6f,.1f}, {2,.5f,.6f,1}, {0}
    };
    for (size_t i=0; i<sizeof cases/sizeof cases[0]; i++) {
        FilmRecipe recipe=film_default_recipe();
        FilmDevelopCanvas canvas={0};
        FilmDevelopOptions options={.raw_midtones=cases[i][1]};
        recipe.input_tone.value[FILM_TONE_EV]=cases[i][0];
        recipe.output_tone.value[FILM_TONE_MID]=cases[i][2];
        recipe.tone.value[FILM_TONE_SATURATION]=cases[i][3];
        if (film_raw_scene_grade("film-raw-scene-grade/v1",scene,&recipe,lut,&options,&canvas)!=FILM_OK)
            return 1;
        size_t n=3*scene->width*scene->height;
        int failed=fwrite(canvas.pixels,sizeof(uint16_t),n,stdout)!=n;
        film_develop_canvas_free(&canvas);
        if (failed) return 1;
    }
    return 0;
}

static int compare_looks(int argc, char **argv)
{
    FilmFrame frame={0};
    FilmRawScene scene={0};
    int dense=!strcmp(argv[1],"film-ev-grid/v1");
    int grid=dense||!strcmp(argv[1],"film-offline-isp/v1");
    float params[8];
    if (grid) {
        if (fread(params,sizeof params,1,stdin)!=1 || fgetc(stdin)!=EOF) return 2;
        for (int i=0;i<8;i++)
            if (!isfinite(params[i]) || (i<4 ? params[i]<0 || params[i]>128 :
                i<7 ? params[i]<.25f || params[i]>4 : params[i]!=0 && params[i]!=1)) return 2;
    }
    FILE *f=fopen(argv[2],"rb");
    if (!f) return 1;
    FilmStatus status=film_dng_read("film-dng-read/v1",f,&frame);
    fclose(f);
    FilmRawIsp isp=film_raw_isp_default();
    FilmDevelopOptions options={0};
    if (status==FILM_OK && (grid ? params[7]!=0 : !strcmp(argv[3],"looks-ccm"))) {
        status=film_raw_ccm_trial("film-raw-ccm-trial/v1",&isp);
        options.raw_isp=&isp;
    }
    if (grid && status==FILM_OK) {
        memcpy(isp.black,params,sizeof isp.black);
        memcpy(isp.wb,params+4,sizeof isp.wb);
        options.raw_isp=&isp;
    }
    if (status==FILM_OK) status=film_raw_frame_scene(&frame,&options,&scene);
    film_frame_free(&frame);
    int failed=status!=FILM_OK || scene.width!=640 || scene.height!=480;
    /* Pointwise default grade only. Sample after full-resolution demosaic. */
    if (!failed && grid) {
        for (unsigned y=0;y<60;y++)
            for (unsigned x=0;x<80;x++)
                scene.pixels[y*80+x]=scene.pixels[(y*8+3)*640+x*8+3];
        scene.width=80;
        scene.height=60;
        failed=fwrite(scene.pixels,sizeof(FilmRgb),4800,stdout)!=4800;
    }
    FilmRgb scaled[4800];
    for (int i=3; i<argc && !failed; i++) {
        FilmLut lut={0};
        FilmRecipe recipe=film_default_recipe();
        FilmDevelopCanvas canvas={0};
        if (i==3) recipe.profile.strength=0;
        else if (film_lut_load_path(argv[i],&lut,NULL)!=FILM_OK) {
            fprintf(stderr,"Cannot load %s\n",argv[i]);
            failed=1;
            break;
        }
        size_t count=dense?sizeof film_ev_ticks/sizeof *film_ev_ticks:3;
        for (size_t k=0;k<count && !failed;k++) {
            float ev=dense?film_ev_ticks[k]/12.f:2.f*(float)k-2.f;
            FilmRawScene input=scene;
            float legal=film_tone_limit(FILM_TONE_EV,ev);
            if (legal!=ev) {
                if (!dense || scene.width*scene.height!=4800) {failed=1;break;}
                float gain=exp2f(ev-legal);
                for (unsigned j=0;j<4800;j++) {
                    FilmRgb p=scene.pixels[j];
                    scaled[j]=(FilmRgb){p.r*gain,p.g*gain,p.b*gain};
                }
                input.pixels=scaled;
            }
            recipe.input_tone.value[FILM_TONE_EV]=legal;
            size_t n=3*scene.width*scene.height;
            failed=film_raw_scene_grade("film-raw-scene-grade/v1",&input,&recipe,i==3?NULL:&lut,NULL,&canvas)!=FILM_OK ||
                   fwrite(canvas.pixels,sizeof(uint16_t),n,stdout)!=n;
            film_develop_canvas_free(&canvas);
        }
        film_lut_free(&lut);
    }
    film_raw_scene_free(&scene);
    return failed || fflush(stdout)!=0;
}

int main(int argc, char **argv)
{
    if (argc>=5 && !strcmp(argv[1],"film-ev-grid/v1") &&
        film_runtime_source_valid(argv[1]) && !strcmp(argv[3],"range"))
        return compare_looks(argc,argv);
    if (argc>=5 && !strcmp(argv[1],"film-offline-isp/v1") &&
        film_runtime_source_valid(argv[1]) && !strcmp(argv[3],"grid"))
        return compare_looks(argc,argv);
    if (argc>=5 && !strcmp(argv[1],"film-offline-looks/v1") &&
        film_runtime_source_valid(argv[1]) && (!strcmp(argv[3],"looks") || !strcmp(argv[3],"looks-ccm")))
        return compare_looks(argc,argv);
    if (argc!=5 || strcmp(argv[1],"film-offline-replay/v1") ||
        !film_runtime_source_valid(argv[1]) ||
        (strcmp(argv[4],"scene") && strcmp(argv[4],"sweep") && strcmp(argv[4],"pica"))) return 2;
    FilmFrame frame={0};
    FilmRawScene scene={0};
    FilmLut lut={0};
    FilmDevelopCanvas canvas={0};
    FilmRecipe recipe=film_default_recipe();
    int failed=1;
    FILE *f=fopen(argv[2],"rb");
    if (!f) return 1;
    FilmStatus s=film_dng_read("film-dng-read/v1",f,&frame);
    fclose(f);
    if (s!=FILM_OK || film_raw_frame_scene(&frame,NULL,&scene)!=FILM_OK ||
        scene.width!=640 || scene.height!=480 ||
        film_lut_load_path(argv[3],&lut,NULL)!=FILM_OK || !lut.has_transfer ||
        lut.input!=FILM_FLOG2C || lut.output!=FILM_REC709 || lut.trilinear) goto done;
    if (!strcmp(argv[4],"pica")) failed=replay(&scene,&lut);
    else if (!strcmp(argv[4],"sweep")) failed=sweep(&scene,&lut);
    else {
        size_t n=scene.width*scene.height;
        if (film_raw_scene_grade("film-raw-scene-grade/v1",&scene,&recipe,&lut,NULL,&canvas)!=FILM_OK) goto done;
        failed=fwrite(scene.pixels,sizeof(FilmRgb),n,stdout)!=n ||
               fwrite(canvas.pixels,sizeof(uint16_t),3*n,stdout)!=3*n;
    }
done:
    film_develop_canvas_free(&canvas);
    film_lut_free(&lut);
    film_raw_scene_free(&scene);
    film_frame_free(&frame);
    return failed || fflush(stdout)!=0;
}
