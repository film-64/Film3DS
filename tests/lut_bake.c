#include "film.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>

static float error(FilmRgb a,FilmRgb b)
{
    return fmaxf(fabsf(a.r-b.r),fmaxf(fabsf(a.g-b.g),fabsf(a.b-b.b)));
}

int main(void)
{
    FilmLut lut={.size=5,.min={-.1f,0,.2f},.max={1.3f,.8f,1.1f}};
    lut.samples=malloc(125*sizeof *lut.samples);
    assert(lut.samples);
    for(unsigned i=0;i<125;++i){
        float x=(i%5)/4.f,y=(i/5%5)/4.f,z=(i/25)/4.f;
        lut.samples[i]=(FilmRgb){.1f+.8f*x*x+.1f*y*z,.18f+.72f*y*y+.03f*x*z,.02f+.71f*z*z+.2f*x*y};
    }
    FilmRecipe recipe={0};
    const float strengths[]={.01f,.25f,.63f,.99f};
    float worst=0;
    for(unsigned mode=0;mode<2;++mode){
        lut.trilinear=mode!=0;
        for(unsigned j=0;j<sizeof strengths/sizeof strengths[0];++j){
            recipe.profile.strength=strengths[j];
            assert(film_lut_bake_blend(&lut,&recipe.profile)==FILM_OK);
            FilmLut live=lut,baked=lut;
            live.blend_samples=NULL;baked.samples=lut.blend_samples;
            FilmGrade la=film_grade_prepare(&live,&recipe.profile),lb=film_grade_prepare(&lut,&recipe.profile);
            FilmDevelopGrade da=film_develop_grade_prepare(&live,&recipe),db=film_develop_grade_prepare(&lut,&recipe);
            bool bake_seen=false;
            for(unsigned i=0;i<=32;++i)for(unsigned k=0;k<=32;++k)for(unsigned l=0;l<=32;++l){
                FilmRgb input={lut.min.r+(lut.max.r-lut.min.r)*i/32.f,
                               lut.min.g+(lut.max.g-lut.min.g)*k/32.f,
                               lut.min.b+(lut.max.b-lut.min.b)*l/32.f};
                FilmRgb a=film_grade_pixel(input,&la),b=film_grade_pixel(input,&lb);
                worst=fmaxf(worst,error(a,b));
                if(i>0&&k>0&&l>0&&i<32&&k<32&&l<32){
                    /* film_grade_pixel clamps as its last step; compare at a bounded point. */
                    FilmRgb exact=film_lut_sample(&baked,input);
                    if(exact.r<1 && exact.g<1 && exact.b<1 && exact.r>0 && exact.g>0 && exact.b>0 && error(a,exact)>0){
                        assert(error(b,exact)==0);bake_seen=true;
                    }
                }
            }
            assert(bake_seen);
            const FilmRgb outside[]={{-.21f,.25f,.5f},{.25f,.81f,.5f},{.25f,.3f,1.4f}};
            for(unsigned i=0;i<3;++i){
                assert(error(film_grade_pixel(outside[i],&la),film_grade_pixel(outside[i],&lb))==0);
                assert(error(film_develop_grade_pixel(outside[i],&da),film_develop_grade_pixel(outside[i],&db))==0);
            }
            FilmRgb linear={.18f,.35f,.52f};
            assert(error(film_scene_grade_pixel(linear,&da),film_scene_grade_pixel(linear,&db))<2e-6f);
            recipe.profile.strength=.51f; /* an edited preset falls back */
            FilmRgb mid={.31f,.41f,.67f};
            assert(error(film_grade_pixel(mid,&la),film_grade_pixel(mid,&lb))==0);
        }
    }
    assert(worst<2e-6f);
    printf("LUT blend: max in-domain code delta %.9g\n",(double)worst);
    lut.shadow_shaper=true;
    assert(film_lut_bake_blend(&lut,&recipe.profile)==FILM_UNSUPPORTED && !lut.blend_samples);
    lut.shadow_shaper=false;
    lut.has_transfer=true;
    lut.input=FILM_FLOG2C;
    assert(film_lut_bake_blend(&lut,&recipe.profile)==FILM_UNSUPPORTED && !lut.blend_samples);
    lut.has_transfer=false;
    lut.samples[0].r=40;
    assert(film_lut_bake_blend(&lut,&recipe.profile)==FILM_UNSUPPORTED && !lut.blend_samples);
    film_lut_free(&lut);
    return 0;
}
