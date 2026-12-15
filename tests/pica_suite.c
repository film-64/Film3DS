#include "pica_suite.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
static FilmRgb src[PN];
static uint8_t exact[PN*3],fast[PN*3];
static void verify(const FilmLut *lut)
{
    for(PMode m=COPY;m<PCOUNT;m++){
        PPlan p={0};PTable t={0};
        assert(p_compile(m,&p)==FILM_OK);
        assert(p.passes>=1&&p.passes<=2);
        for(unsigned j=0;j<p.passes;j++){
            assert(p.pass[j].units<8&&p.pass[j].count&&p.pass[j].count<=6);
            assert(p.pass[j].ops[0].a!=PREV);
        }
        assert(p_table(m,lut,&t)==FILM_OK);
        p_reference(m,&t,src,exact,false);
        p_reference(m,&t,src,fast,true);
        if(m<RAW_GAIN)assert(!memcmp(exact,fast,sizeof fast));
        if(m>=CUBE17){
            FilmDevelopCanvas c={0};
            FilmRawScene scene={PW,PH,src};
            FilmDevelopOptions o={.raw_midtones=t.stack?.5f:0};
            FilmRecipe r=t.recipe;r.input_tone.value[FILM_TONE_EV]=t.stack?1:0;
            assert(film_raw_scene_grade(&scene,&r,lut,&o,&c)==FILM_OK);
            for(unsigned i=0;i<PN*3;i++)assert(abs((c.pixels[i]+128)/257-exact[i])<=1);
            film_develop_canvas_free(&c);
        }
        free(t.cube);
    }
}
int main(int argc,char **argv)
{
    FilmLut lut={0};PPlan plan;PTable t;
    assert(argc>=3&&film_lut_load_path(argv[1],&lut,NULL)==FILM_OK);
    assert(p_compile(PCOUNT,&plan)==FILM_INVALID);
    assert(p_table(CUBE33,NULL,&t)==FILM_UNSUPPORTED);
    assert(p_compile(FUSED,&plan)==FILM_OK&&plan.pass[0].count==6);
    assert(p_compile(GRAIN3,&plan)==FILM_OK&&plan.pass[0].units==7);
    p_input(NULL,0,0,src);verify(&lut);
    for(int j=2;j<argc;j++){
        FilmFrame f={0};FilmRawScene scene={0};
        assert(film_frame_read(argv[j],&f)==FILM_OK);
        assert(film_raw_frame_scene(&f,NULL,&scene)==FILM_OK);
        assert(scene.width==640&&scene.height==480);
        p_input(&scene,1,1,src);verify(&lut);
        film_raw_scene_free(&scene);film_frame_free(&f);
    }
    film_lut_free(&lut);
    printf("PASS %d modes, synthetic + %d RAW crops\n",PCOUNT,argc-2);
}
