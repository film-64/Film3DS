#ifndef FILM_LUT_BAKE_INTERNAL_H
#define FILM_LUT_BAKE_INTERNAL_H
#include "film.h"

/* Bound extra memory and restrict float error / extreme downstream amplification.
 * Nothing outside this subset needs to opt out manually: keep it live. */
enum { FILM_LUT_BAKE_MAX = 65 };
#define FILM_LUT_BAKE_LIMIT 4.0f
size_t film_lut_blend_count(const FilmLut *, const FilmProfile *);
#endif
