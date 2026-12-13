#ifndef FILM_CAMERA_DR_H
#define FILM_CAMERA_DR_H
#include "platform_camera.h"
#include "exposure_matrix.h"

/* CAMU levels are not stops. These are bounded starting points for highlight protection. */
static inline unsigned film_dr_select(unsigned mode,float fraction)
{
    return mode==3 ? (fraction>=.03f?2u:fraction>=.003f?1u:0u) : mode;
}
static inline int film_dr_level(int base,unsigned strength)
{
    if(strength>2)return base;
    int level=base+film_dr_bias[strength];
    return level<FILM_EXPOSURE_MIN?FILM_EXPOSURE_MIN:level;
}
static inline FilmExposureCurve film_dr_curve(int base,int applied)
{
    float amount=(base-applied)*.25f;
    return (FilmExposureCurve){.shadows=1.25f*amount,.midtones=.65f*amount,
                              .highlights=0,.shoulder=amount>0?.9f-.3f*amount:0};
}
#endif
