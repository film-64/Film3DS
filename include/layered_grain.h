#ifndef FILM_LAYERED_GRAIN_H
#define FILM_LAYERED_GRAIN_H
#include "film.h"
typedef struct FilmLayeredGrain {
    float amount,size,coarse,shadow,mid,highlight;
    unsigned reference_width;
    uint32_t seed;
    bool noise_budget;
} FilmLayeredGrain;
typedef struct FilmGrainTexture { unsigned side;float code[9];int16_t *pixels; } FilmGrainTexture;
typedef FilmStatus (*FilmGrainMixer)(unsigned,unsigned,const float *,float *);
/* CPU-side inputs for a synchronous GPU grain pass. Zero-init and retain
 * between passes; no contents are preserved when capacity must grow. */
typedef struct {
    float *planes,*sigma;
    uint8_t *zero_mask,*response_code;
    size_t capacity;
} FilmGrainGpuWorkspace;
FilmStatus film_grain_gpu_workspace_reserve(FilmGrainGpuWorkspace *,size_t);
void film_grain_gpu_workspace_free(FilmGrainGpuWorkspace *);
/* Quiet-region developed luma variance on [0,1] in three tone bands. */
void film_grain_noise_variance(const FilmImage *,float [3]);
float film_grain_noise_at(float code,const float [3]);
float film_grain_linear_luma(const uint8_t [3]);
FilmStatus film_grain_gpu_encoding(const float *,size_t,float *);
FilmStatus film_grain_response_prepare(const FilmImage *,const FilmLayeredGrain *,
    const FilmGrainProfile *,const FilmGrainTexture *,float *,float *,uint8_t *);
FilmStatus film_grain_gpu_mask_row(const float *,const float *,const uint8_t *,unsigned,uint8_t (*)[5]);
FilmStatus film_grain_gpu_masks(const float [3],float,uint8_t,uint8_t [5]);
FilmStatus film_grain_layered_mix(FilmImage *,const FilmLayeredGrain *,
    const FilmGrainProfile *,const FilmGrainTexture *,FilmGrainMixer);
FilmStatus film_grain_texture_load(FILE *file,FilmGrainTexture *out);
void film_grain_texture_free(FilmGrainTexture *texture);
FilmStatus film_grain_layered(FilmImage *image,
    const FilmLayeredGrain *params,const FilmGrainProfile *measured);
FilmStatus film_grain_layered_texture(FilmImage *image,
    const FilmLayeredGrain *params,const FilmGrainProfile *measured,const FilmGrainTexture *texture);
#endif
