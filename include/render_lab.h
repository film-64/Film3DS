#ifndef FILM_RENDER_LAB_H
#define FILM_RENDER_LAB_H
#include "film.h"
typedef struct {
    const char *dir;
    uint64_t (*now_us)(void);
    bool (*next)(const char *,const char *);
    unsigned failed,done;
    bool cancelled;
} FilmRenderLab;
/* Probe-only, synchronous. Destination is a fresh local debug directory. */
FilmStatus film_render_lab(const char *,FilmRenderLab *,const FilmFrame *,const FilmLut *,const FilmLut *);
#endif
