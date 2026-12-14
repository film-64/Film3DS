#include "raw_darkroom.h"
#include "film_runtime_contract.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum {N=40*30};
static struct {unsigned n,low,high,edge,extend,mapped,zero,max,white,both;} counts;
static bool boundary[N];
void film_observe_lut(FilmRgb p,const FilmLut *lut,bool extended,FilmRgb out)
{
    bool lo=p.r<lut->min.r||p.g<lut->min.g||p.b<lut->min.b;
    bool hi=p.r>lut->max.r||p.g>lut->max.g||p.b>lut->max.b;
    bool clamped=(lo||hi)&&!extended;
    if(counts.n<N)boundary[counts.n]=clamped;
    counts.n++;
    counts.low+=lo;
    counts.high+=hi;
    counts.edge+=clamped;
    counts.extend+=extended;
    counts.mapped+=out.r>=1||out.g>=1||out.b>=1;
}

static int measure(FilmRawScene scene,FilmLut *lut,int index)
{
    /* raw midtone EV, output midtone, saturation */
    static const float cases[][3]={{0},{2.5f},{-2.5f},{0,1},{0,-1},{0,0,1},{0,0,-1},
        {2.5f,1,1},{2.5f,1,-1},{2.5f,-1,1},{2.5f,-1,-1},
        {-2.5f,1,1},{-2.5f,1,-1},{-2.5f,-1,1},{-2.5f,-1,-1}};
    FilmRgb pixels[N];
    FilmRawScene input={40,30,pixels};
    for(size_t k=0;k<sizeof film_ev_ticks/sizeof *film_ev_ticks;k++){
        float ev=film_ev_ticks[k]/12.f,legal=film_tone_limit(FILM_TONE_EV,ev);
        float gain=exp2f(ev-legal);
        for(unsigned j=0;j<N;j++){
            FilmRgb p=scene.pixels[(3+j/40*16)*640+3+j%40*16];
            pixels[j]=(FilmRgb){p.r*gain,p.g*gain,p.b*gain};
        }
        for(unsigned c=0;c<sizeof cases/sizeof *cases;c++){
            FilmRecipe r=film_default_recipe();
            r.input_tone.value[FILM_TONE_EV]=legal;
            r.output_tone.value[FILM_TONE_MID]=cases[c][1];
            r.tone.value[FILM_TONE_SATURATION]=cases[c][2];
            FilmDevelopOptions o={.raw_midtones=cases[c][0]};
            FilmDevelopCanvas out={0};
            memset(&counts,0,sizeof counts);
            if(film_raw_scene_grade("film-raw-scene-grade/v1",&input,&r,lut,&o,&out)!=FILM_OK)return 1;
            if(counts.n!=N){film_develop_canvas_free(&out);return 1;}
            for(unsigned j=0;j<N;j++){
                uint16_t *p=out.pixels+j*3;
                unsigned high=(p[0]==65535)+(p[1]==65535)+(p[2]==65535);
                counts.zero+=!p[0]||!p[1]||!p[2];
                counts.max+=high>0;
                counts.white+=high==3;
                counts.both+=high&&boundary[j];
            }
            film_develop_canvas_free(&out);
            if(printf("%d,%d,%g,%g,%g,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",index,film_ev_ticks[k],
                cases[c][0],cases[c][1],cases[c][2],counts.n,counts.low,counts.high,counts.edge,
                counts.extend,counts.mapped,counts.zero,counts.max,counts.white,counts.both)<0)return 1;
        }
    }
    return 0;
}

int main(int argc,char **argv)
{
    if(argc<4||strcmp(argv[1],"film-lut-limits/v1")||!film_runtime_source_valid(argv[1]))return 2;
    FilmFrame frame={0};
    FilmRawScene scene={0};
    FILE *f=fopen(argv[2],"rb");
    if(!f)return 1;
    FilmStatus s=film_dng_read("film-dng-read/v1",f,&frame);
    fclose(f);
    if(s==FILM_OK)s=film_raw_frame_scene(&frame,NULL,&scene);
    film_frame_free(&frame);
    int fail=s!=FILM_OK||scene.width!=640||scene.height!=480;
    for(int i=3;i<argc&&!fail;i++){
        FilmLut lut={0};
        fail=film_lut_load_path(argv[i],&lut,NULL)!=FILM_OK||measure(scene,&lut,i-3);
        film_lut_free(&lut);
    }
    film_raw_scene_free(&scene);
    return fail||fflush(stdout)!=0;
}
