#ifndef FILM_GPU_COST_H
#define FILM_GPU_COST_H
#include <stdint.h>
#include <stdbool.h>

static inline double film_cost_median(double a,double b,double c)
{
    if(a>b){double tmp=a;a=b;b=tmp;}
    return b<c?b:(a<c?c:a);
}

/* A failed measurement stays missing. Never pair different passes. */
static inline bool film_cost_summary(uint64_t us[3][2],double *ratio,double *saved_ms)
{
    double speed[3],delta[3];
    for(unsigned i=0;i<3;i++){
        if(!us[i][0]||!us[i][1])return false;
        speed[i]=(double)us[i][0]/us[i][1];
        delta[i]=((double)us[i][0]-us[i][1])/1000;
    }
    *ratio=film_cost_median(speed[0],speed[1],speed[2]);
    *saved_ms=film_cost_median(delta[0],delta[1],delta[2]);
    return true;
}
#endif
