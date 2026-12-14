/* Emit ungraded scene pairs only to the host regression process. */
#include "darkroom.h"
#include "roll.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(int argc,char **argv)
{
    assert(argc==2);
    FilmFrame f={0};
    FilmRawIsp isp;
    assert(film_frame_read(argv[1],&f)==FILM_OK);
    assert(film_shot_isp(&f,&isp)==FILM_OK);
    assert(f.source.width==640 && f.source.height==480);
    _Static_assert(sizeof(FilmRgb)==3*sizeof(float),"packed RGB");
    FilmDevelopOptions opts={.raw_isp=&isp};
    FilmRawScene base={0};
    assert(film_raw_frame_scene(&f,&opts,&base)==FILM_OK);
    for(int i=0;i<=2;i++){
        FilmRawScene scene={0};
        opts.raw_denoise=i*.5f;
        assert(film_raw_frame_scene(&f,&opts,&scene)==FILM_OK);
        if(!i)assert(!memcmp(base.pixels,scene.pixels,640*480*sizeof(FilmRgb)));
        assert(fwrite(scene.pixels,sizeof(FilmRgb),640*480,stdout)==640*480);
        film_raw_scene_free(&scene);
    }
    film_raw_scene_free(&base);
    film_frame_free(&f);
}
