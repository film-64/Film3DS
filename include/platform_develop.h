#ifndef FILM_PLATFORM_DEVELOP_H
#define FILM_PLATFORM_DEVELOP_H
#include "film.h"
#include "layered_grain.h"
/* GPU completion may replace pixels. Input must own film_image_alloc memory;
 * failure preserves it, success transfers the completed image without copying. */
FilmStatus film_3ds_grain_layered(const char *,FilmImage *,const FilmLayeredGrain *,
    const FilmGrainProfile *,const FilmGrainTexture *);
void film_3ds_develop_release(void);
FilmStatus film_3ds_canvas_output(const char *,const FilmDevelopCanvas *,const FilmRecipe *,
    const FilmDevelopOptions *,FilmImage *);

enum { FILM_LAB_NORMAL, FILM_LAB_TEV, FILM_LAB_OVERLAY, FILM_LAB_HYBRID };
#ifdef FILM_AE_PROBE
FilmStatus film_3ds_lab_output(const char *,const FilmDevelopCanvas *,const FilmRecipe *,
    const FilmDevelopOptions *,FilmImage *);
#endif
typedef struct FilmGpuOutputTiming {
    unsigned lab_method;
    uint64_t hybrid_cpu_ticks;
    uint64_t cpu_prepare_ticks, upload_ticks, submit_ticks, transfer_ticks;
    uint64_t queue_wait_ticks, layout_ticks, output_ticks;
    unsigned tiles;
    bool partitioned;
} FilmGpuOutputTiming;

typedef struct {
    bool gpu_accepted;
    const char *gpu_error;
    unsigned tiles, sample_max;
    unsigned max_error, p99_error, seam_error;
    unsigned peak_x, peak_y, over_four;
    double mean_error;
    uint64_t cpu_us, gpu_us;
} FilmResizeQuality;

FilmStatus film_3ds_resize_quality(const FilmImage *image, unsigned factor, FilmResizeQuality *quality);

typedef struct {
    unsigned max_error, p99_error;
    double mean_error;
    uint64_t prepare_us, cpu_us, gpu_us;
} FilmLayerQuality;

const char *film_3ds_layer_quality(unsigned side, FilmLayerQuality *quality);
#endif
