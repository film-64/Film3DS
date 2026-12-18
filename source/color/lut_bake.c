#include "lut_bake_internal.h"

#include <math.h>
#include <stdlib.h>

static bool bounded(FilmRgb rgb)
{
    return fabsf(rgb.r)<=FILM_LUT_BAKE_LIMIT && fabsf(rgb.g)<=FILM_LUT_BAKE_LIMIT &&
           fabsf(rgb.b)<=FILM_LUT_BAKE_LIMIT;
}

size_t film_lut_blend_count(const FilmLut *lut,const FilmProfile *profile)
{
    if(!lut || !profile || !lut->samples || lut->size<2 || lut->size>FILM_LUT_BAKE_MAX ||
       !(profile->strength>0 && profile->strength<1) || lut->shadow_shaper || lut->vendor_transfer ||
       (lut->has_transfer?lut->input:profile->input)!=FILM_SRGB ||
       (lut->has_transfer?lut->output:profile->output)!=FILM_SRGB ||
       !bounded(lut->min) || !bounded(lut->max) || lut->min.r>=lut->max.r ||
       lut->min.g>=lut->max.g || lut->min.b>=lut->max.b)return 0;
    return (size_t)lut->size*lut->size*lut->size;
}

FilmStatus film_lut_bake_blend(FilmLut *lut,const FilmProfile *profile)
{
    if(!lut || !profile)return FILM_INVALID;
    free(lut->blend_samples);
    lut->blend_samples=NULL;
    size_t count=film_lut_blend_count(lut,profile);
    if(!count)return FILM_UNSUPPORTED;
    FilmRgb *blend=malloc(count*sizeof *blend);
    if(!blend)return FILM_NOMEM;
    unsigned n=lut->size;
    const float a=1-profile->strength,b=profile->strength;
    /* Both original output and encoded identity are affine in each tetrahedron
     * and multi-affine in each trilinear cell. Bake their blend at the corners.
     * Outside the CUBE domain the identity and extended/clamped sample differ. */
    for(size_t i=0;i<count;++i){
        FilmRgb sample=lut->samples[i];
        if(!bounded(sample)){free(blend);return FILM_UNSUPPORTED;}
        float x=(float)(i%n)/(n-1),y=(float)(i/n%n)/(n-1),z=(float)(i/n/n)/(n-1);
        float r=lut->min.r+x*(lut->max.r-lut->min.r);
        float g=lut->min.g+y*(lut->max.g-lut->min.g);
        float blue=lut->min.b+z*(lut->max.b-lut->min.b);
        blend[i]=(FilmRgb){a*r+b*sample.r,a*g+b*sample.g,a*blue+b*sample.b};
    }
    lut->blend_strength=b;
    lut->blend_samples=blend;
    return FILM_OK;
}
