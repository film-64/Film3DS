/* Uniform code-space stimuli: compare table samples and display output. */
#include "raw_darkroom.h"
#include "color_encoding.h"
#include <assert.h>
#include <stdio.h>
int main(int argc,char **argv)
{
    enum { N=16*16*16 };
    FilmRgb input[N],direct[N];
    FilmRawScene scene={64,64,input};
    for(int i=0;i<N;i++){
        FilmRgb code={(i%16)/15.f,((i/16)%16)/15.f,(i/256)/15.f};
        input[i]=film_color_decode_linear(code,FILM_SRGB);
    }
    for(int j=1;j<argc;j++){
        FilmLut lut={0};
        assert(film_lut_load_path(argv[j],&lut,NULL)==FILM_OK);
        FilmRecipe r=film_default_recipe();
        if(lut.has_transfer){r.profile.input=lut.input;r.profile.output=lut.output;}
        for(int i=0;i<N;i++){
            FilmRgb code={(i%16)/15.f,((i/16)%16)/15.f,(i/256)/15.f};
            direct[i]=film_lut_sample(&lut,code);
        }
        FilmDevelopCanvas out={0};
        assert(film_raw_scene_grade("film-raw-scene-grade/v1",&scene,&r,&lut,NULL,&out)==FILM_OK);
        assert(fwrite(direct,sizeof(FilmRgb),N,stdout)==N);
        assert(fwrite(out.pixels,sizeof(uint16_t),N*3,stdout)==N*3);
        film_develop_canvas_free(&out);film_lut_free(&lut);
    }
}
