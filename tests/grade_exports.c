/* Local acceptance test. Input: original DNG, new output directory, atlas, LUTs. */
#include "darkroom.h"
#include "layered_grain.h"
#include "raw_darkroom.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(int argc,char **argv)
{
    assert(argc>4);
    FilmGrainProfile profile;
    FilmGrainTexture texture={0};
    FILE *f=fopen("romfs/grain/medium.f3g","rb");
    assert(f && film_grain_profile_load(f,&profile)==FILM_OK);
    fclose(f);
    f=fopen(argv[3],"rb");
    assert(f && film_grain_texture_load(f,&texture)==FILM_OK);
    fclose(f);
    FilmFrame frame={0};
    FilmRawScene scene={0};
    assert(film_frame_read(argv[1],&frame)==FILM_OK);
    assert(film_raw_frame_scene(&frame,NULL,&scene)==FILM_OK);
    FilmDevelopOptions opts={.layered_grain=true,.grain=FILM_GRAIN_MEDIUM,.grain_size=1,
        .grain_shadow=.8f,.grain_mid=1.1f,.grain_highlight=.7f,.adaptive_grain=true,
        .grain_renderer=film_grain_layered_texture,.grain_profile=&profile,.grain_texture=&texture};
    for(int i=4;i<argc;i++){
        FilmLut lut={0};
        assert(film_lut_load_path(argv[i],&lut,NULL)==FILM_OK);
        frame.recipe=film_default_recipe();
        frame.recipe.input_tone.value[FILM_TONE_EV]=2;
        frame.recipe.grain_amount=.35f;
        frame.recipe.grain_seed=20261214;
        for(int j=0;j<3;j++){
            FilmDarkroom room={0};
            if(j==2)frame.recipe.grain_seed++;
            assert(film_darkroom_render_output("film-darkroom-output-render/v1",&room,&frame,
                j?&scene:NULL,&lut,&opts)==FILM_OK);
            char path[512];
            int n=snprintf(path,sizeof path,"%s/%02d-%d.jpg",argv[2],i-4,j);
            assert(n>0 && (size_t)n<sizeof path);
            assert(film_darkroom_finish(&room,true,path)==FILM_OK);
        }
        film_lut_free(&lut);
    }
    film_raw_scene_free(&scene);
    film_frame_free(&frame);
    film_grain_texture_free(&texture);
    return 0;
}
