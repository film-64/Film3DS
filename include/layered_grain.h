#ifndef FILM_LAYERED_GRAIN_H
#define FILM_LAYERED_GRAIN_H
#include "film.h"
typedef struct FilmLayeredGrain {
    float amount,size,coarse,shadow,mid,highlight;
    unsigned reference_width;
    uint32_t seed;
} FilmLayeredGrain;
typedef struct FilmGrainTexture { unsigned side;float code[9];int16_t *pixels; } FilmGrainTexture;
typedef FilmStatus (*FilmGrainMixer)(unsigned,unsigned,const float *,float *);
float film_grain_linear_luma(const uint8_t [3]);
FilmStatus film_grain_gpu_encoding(const char *,const float *,size_t,float *);
FilmStatus film_grain_response_prepare(const char *,const FilmImage *,const FilmLayeredGrain *,
    const FilmGrainProfile *,const FilmGrainTexture *,float *,float *,uint8_t *);
FilmStatus film_grain_gpu_mask_row(const char *,const float *,const float *,const uint8_t *,unsigned,uint8_t (*)[5]);
FilmStatus film_grain_gpu_masks(const char *,const float [3],float,uint8_t,uint8_t [5]);
FilmStatus film_grain_layered_mix(const char *,FilmImage *,const FilmLayeredGrain *,
    const FilmGrainProfile *,const FilmGrainTexture *,FilmGrainMixer);
FilmStatus film_grain_texture_load(FILE *file,FilmGrainTexture *out);
void film_grain_texture_free(FilmGrainTexture *texture);
FilmStatus film_grain_layered(const char *source,FilmImage *image,
    const FilmLayeredGrain *params,const FilmGrainProfile *measured);
FilmStatus film_grain_layered_texture(const char *source,FilmImage *image,
    const FilmLayeredGrain *params,const FilmGrainProfile *measured,const FilmGrainTexture *texture);
#endif
