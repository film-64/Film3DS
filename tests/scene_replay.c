/* Natural pairs only. Exercise bound WB, meter, preset bake, repeated
 * rendering from a single immutable scene and full-frame preview parity. */
#include "darkroom.h"
#include "roll.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

int main(int argc,char **argv)
{
    assert(argc>2);
    FilmFrame f={0};
    assert(film_frame_read(argv[1],&f)==FILM_OK);
    FilmRawIsp isp;
    assert(film_shot_isp(&f,&isp)==FILM_OK);
    assert(f.source.width==640&&f.source.height==480);
    FilmRawScene scene={0};
    FilmDevelopOptions decode={.raw_isp=&isp,.raw_denoise=getenv("FILM_TEST_NR")?.75f:0};
    assert(film_raw_frame_scene(&f,&decode,&scene)==FILM_OK);
    FilmSceneCurve cache={0};
    assert(film_bake_scene_curve(&cache,.5f,.25f,-.5f)==FILM_OK);
    FilmDevelopOptions o={.curve_cache=&cache,.raw_shadows=.5f,.raw_midtones=.25f,.raw_highlights=-.5f};
    assert(film_scene_meter(&scene,&o.meter_ev)==FILM_OK);
    FilmRgb sample[1200];
    for(int i=0;i<1200;i++)sample[i]=scene.pixels[(3+i/40*16)*640+3+i%40*16];
    FilmRawScene grid={40,30,sample};
    for(int k=2;k<argc;k++){
        FilmLut lut={0};
        assert(film_lut_load_path(argv[k],&lut,NULL)==FILM_OK);
        f.recipe=film_default_recipe();
        if(lut.has_transfer){f.recipe.profile.input=lut.input;f.recipe.profile.output=lut.output;}
        FilmDevelopCanvas base={0};
        double mean[2]={0};
        unsigned worst=0;
        for(int j=0;j<10;j++){
            FilmDevelopOptions opts=o;
            if(j==0)opts.meter_ev=0;
            if(j==2)opts.curve_cache=NULL;
            FilmDevelopCanvas a={0};
            assert(film_raw_scene_grade("film-raw-scene-grade/v1",&grid,&f.recipe,&lut,&opts,&a)==FILM_OK);
            if(j<2)for(unsigned i=0;i<3600;i++)mean[j]+=a.pixels[i]/(3600.*65535.);
            if(j==1){base=a;continue;}
            if(j==2)for(unsigned i=0;i<3600;i++){
                unsigned d=abs((int)base.pixels[i]-a.pixels[i]);if(d>worst)worst=d;
            }
            if(j>2)assert(!memcmp(base.pixels,a.pixels,7200));
            film_develop_canvas_free(&a);
        }
        film_develop_canvas_free(&base);
        if(getenv("FILM_TEST_FULL")){
            FilmDarkroom view={0},out={0};
            assert(film_darkroom_scene_preview(&view,&scene,&f.recipe,&lut,&o)==FILM_OK);
            assert(film_darkroom_render_output("film-darkroom-output-render/v1",&out,&f,&scene,&lut,&o)==FILM_OK);
            assert(view.preview.width==640&&view.preview.height==480&&out.preview.width==640&&out.preview.height==480);
            assert(!memcmp(view.preview.pixels,out.preview.pixels,640*480*3));
            film_darkroom_discard(&out);
            /* Reopen the actual file. Reconstruct the sensor transform and
             * compare with a render using no resident scene. */
            FilmFrame fresh={0};
            assert(film_frame_read(argv[1],&fresh)==FILM_OK);
            FilmRawIsp reread;
            assert(film_shot_isp(&fresh,&reread)==FILM_OK);
            FilmDevelopOptions cold=o;
            cold.raw_isp=&reread;
            cold.raw_denoise=decode.raw_denoise;
            fresh.recipe=f.recipe;
            assert(film_darkroom_render_output("film-darkroom-output-render/v1",&out,&fresh,NULL,&lut,&cold)==FILM_OK);
            assert(out.preview.width==640&&out.preview.height==480);
            assert(!memcmp(view.preview.pixels,out.preview.pixels,640*480*3));
            film_frame_free(&fresh);
            film_darkroom_discard(&view);film_darkroom_discard(&out);
        }
        printf("%s,%d,%.7f,%.7f,%.7f,%u\n",argv[1],k-2,o.meter_ev,mean[0],mean[1],worst);
        fflush(stdout);
        film_lut_free(&lut);
    }
    film_raw_scene_free(&scene);film_frame_free(&f);
}
