#include "render_lab.h"
#include <assert.h>
#include <time.h>
#include <sys/stat.h>
static uint64_t us(void){struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000+t.tv_nsec/1000;}
static bool next(const char *p,const char *c){(void)p;(void)c;return true;}
int main(int argc,char **argv)
{
    assert(argc==5 && !mkdir(argv[1],0700));
    FilmRenderLab lab={argv[1],us,next,0,0,false};
    FilmFrame frame={0}; FilmLut look={0},fuji={0};
    assert(film_render_lab("fake",&lab,&frame,NULL,NULL)==FILM_STATE);
    assert(film_frame_read(argv[2],&frame)==FILM_OK);
    assert(film_lut_load_path(argv[3],&look,NULL)==FILM_OK);
    bool missing=argv[4][0]=='-';
    if(!missing)assert(film_lut_load_path(argv[4],&fuji,NULL)==FILM_OK && fuji.input==FILM_FLOG2C);
    assert(film_render_lab("film-darkroom-comparison/v1",&lab,&frame,&look,missing?NULL:&fuji)==FILM_OK);
    printf("%u runs, %u failed\n",lab.done,lab.failed);
    assert(lab.done==133 && lab.failed==(missing?77:0));
    film_lut_free(&look);film_lut_free(&fuji);film_frame_free(&frame);
}
