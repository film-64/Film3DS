#ifndef FILM_H
#define FILM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum {
    FILM_OK, FILM_INVALID, FILM_UNSUPPORTED, FILM_IO, FILM_NOMEM,
    FILM_CORRUPT, FILM_STATE, FILM_DEVICE
} FilmStatus;

typedef enum { FILM_YUYV = 1, FILM_RGB565_LE, FILM_RGB24, FILM_RAW10_RGGB } FilmPixelFormat;
typedef enum { FILM_601_FULL, FILM_601_LIMITED, FILM_709_FULL, FILM_709_LIMITED } FilmYuv;
typedef enum { FILM_4_3, FILM_3_2, FILM_1_1, FILM_16_9 } FilmAspect;
typedef enum { FILM_NATIVE, FILM_150, FILM_200 } FilmScale;
typedef enum { FILM_BILINEAR, FILM_BICUBIC } FilmFilter;
typedef enum { FILM_GRAIN_FINE, FILM_GRAIN_MEDIUM, FILM_GRAIN_COARSE, FILM_GRAIN_COUNT } FilmGrain;
typedef enum { FILM_SRGB, FILM_LINEAR_SRGB, FILM_VENDOR_LOG, FILM_REC709, FILM_FLOG2C } FilmTransfer;

typedef struct { float r, g, b; } FilmRgb;
typedef struct {
    float y_gain, y_offset, r_cr, g_cb, g_cr, b_cb;
} FilmYuvTransform;
typedef struct { float hue, saturation, lightness; } FilmHsl;
typedef struct {
    FilmTransfer input, output;
    float strength, exposure;
    FilmHsl global, zones[12];
} FilmProfile;

typedef struct {
    unsigned size;
    FilmRgb min, max;
    FilmRgb *samples;
    bool trilinear;
    bool shadow_shaper;
    /* CUBE color metadata or a bound adapter. A supported vendor header can
     * supply the encodings when the caller has not provided explicit metadata. */
    bool has_transfer, vendor_transfer;
    FilmTransfer input,output;
    /* Exact parsed file identity (CRC is corruption detection, not security).
     * Optional .cube.f3a metadata is bound to these bytes. Not recipe state. */
    uint64_t source_bytes;
    uint32_t source_crc32;
    bool has_adapter, bypass_raw_shoulder;
    /* F3LUT2 only: explicit scene/display intent, no inference from encoding. */
    bool has_output_intent, scene_output, map_output_peak;
    /* Optional host bake. The loaded LUT/adapter is immutable until freed. */
    FilmRgb *blend_samples;
    float blend_strength;
} FilmLut;

typedef struct {
    const FilmLut *lut;
    const FilmProfile *profile;
    float exposure_gain;
    bool has_hsl;
} FilmGrade;

typedef enum {
    FILM_TONE_EV, FILM_TONE_BLACK, FILM_TONE_MID, FILM_TONE_HIGH,
    FILM_TONE_SHADOWS, FILM_TONE_SHOULDER, FILM_TONE_SATURATION, FILM_TONE_COUNT
} FilmToneControl;

typedef struct { float value[FILM_TONE_COUNT]; } FilmTone;
typedef struct { unsigned kelvin; int red, blue; } FilmWhiteBalance;
typedef struct {
    FilmWhiteBalance controls;
    float matrix[3][3];
    bool ready;
} FilmCreativeWhite;
FilmStatus film_bake_creative_white(FilmCreativeWhite *,FilmWhiteBalance);


/* Exact compilation of fixed creative output controls, not shot EV or RAW. */
typedef struct {
    float curve_controls[3];  /* shadows, midtones, highlights */
    float curve[4][4];
    float post_ev,post_gain;
    bool curve_active,ready;
} FilmOutputBake;

typedef struct {
    FilmGrade grade;
    FilmTone tone;
    FilmTone input_tone;
    float output_curve[4][4];
    float post_gain;
    float input_gain;
    bool active, input_active, output_active;
    float white_balance[3][3];
    bool white_balance_active;
} FilmDevelopGrade;

#define FILM_WARM_LUT_ID "builtin-warm"

typedef struct {
    unsigned width, height;
    FilmPixelFormat format;
    uint8_t *pixels;
} FilmImage;

typedef struct { unsigned x, y, width, height; } FilmRect;
typedef struct { unsigned width, height; uint16_t *pixels; } FilmDevelopCanvas;
typedef struct { float rows[3][3]; } FilmCameraColor;
typedef struct {
    float code[9], rms[9], correlation[9];
} FilmGrainProfile;
struct FilmRawIsp;
struct FilmRawGradeScratch;
struct FilmLayeredGrain;
struct FilmGrainTexture;
struct FilmRecipe;
struct FilmDevelopOptions;
struct FilmGpuOutputTiming;
typedef FilmStatus (*FilmCanvasRenderer)(const FilmDevelopCanvas *,
    const struct FilmRecipe *,const struct FilmDevelopOptions *,FilmImage *);
typedef FilmStatus (*FilmLayeredGrainRenderer)(FilmImage *,
    const struct FilmLayeredGrain *,const FilmGrainProfile *,const struct FilmGrainTexture *);
enum { FILM_CURVE_STEPS=256 };
typedef struct {
    float shadows,midtones,highlights;
    float gains[12*FILM_CURVE_STEPS+1];
    bool ready;
} FilmSceneCurve;
FilmStatus film_bake_scene_curve(FilmSceneCurve *,float,float,float);

typedef struct FilmDevelopOptions {
    struct FilmRawGradeScratch *raw_grade_scratch; /* optional; borrowed for one synchronous RAW grade */
    const FilmOutputBake *output_bake; /* exact coefficients, not pixel samples */
    const FilmSceneCurve *curve_cache; /* borrowed, never serialized */
    const FilmCreativeWhite *white_balance_cache; /* only recipe WB, never sensor WB */
    bool adaptive_grain;
    FilmGrain grain;
    const FilmCameraColor *camera_color;
    const FilmGrainProfile *grain_profile;
    bool halation;
    bool layered_grain;
    bool grain_noise_budget; /* Opt-in compensation for residual developed noise. */
    float grain_size,grain_shadow,grain_mid,grain_highlight;
    const struct FilmGrainTexture *grain_texture;
    FilmLayeredGrainRenderer grain_renderer;
    FilmCanvasRenderer output_renderer;
    struct FilmGpuOutputTiming *output_timing; /* Optional device-only diagnostic. */
    float chroma_denoise;
    float raw_denoise; /* Sensor-domain strength, consumed during scene preparation. */
    bool raw_recover_highlights; /* Optional single-channel RAW estimate before sensor WB. */
    const struct FilmRawIsp *raw_isp; /* explicit image calibration; borrowed */
    float meter_ev; /* scene normalization, separate from creative EV */
    float raw_shadows,raw_midtones,raw_highlights; /* scene EV offsets, -2.5..2.5 */
    float raw_shoulder,raw_local,raw_local_limit; /* late knee (0=off), strength, EV bound */
} FilmDevelopOptions;
FilmStatus film_darkroom_denoise(FilmRgb *,unsigned,unsigned,float);

typedef struct FilmRecipe {
    FilmAspect aspect;
    FilmScale scale;
    FilmFilter filter;
    FilmYuv yuv;
    uint32_t grain_seed;
    float grain_amount;
    float base_saturation;
    unsigned jpeg_quality;
    FilmProfile profile;
    char lut_id[64];
    FilmTone tone;
    /* v4: independent user adjustments; old tone remains a post-LUT legacy trim. */
    FilmTone input_tone;
    int sharpness;
    /* v5: final user H/M/S, independent of the legacy v4 input curves. */
    FilmTone output_tone;
    /* v6: 0 K is original; 0 percent is the legacy/default 100% frame. */
    FilmWhiteBalance white_balance;
    unsigned crop_percent, crop_x, crop_y;
    bool crop_positioned;
} FilmRecipe;

typedef struct {
    FilmImage source;
    FilmRecipe recipe;
    uint64_t captured_at;
    uint32_t exposure_us, iso;
    uint32_t camera;
    /* RAW10 sensor codes in RGGB raster order. Zero white means legacy 1023. */
    uint16_t raw_black[4], raw_white;
    uint16_t exposure_words[6]; /* 3012, 3014, 3056, 3058, 305A, 305C */
    int16_t shot_ccm[9]; /* Unscaled sensor coefficients, all zero if absent. */
    uint8_t shot_wb[3]; /* Stable native RGB gains. All zero when unavailable. */
} FilmFrame;

static inline bool film_shot_ccm_present(const int16_t words[9])
{
    for(unsigned i=0;i<9;i++)if(words[i])return true;
    return false;
}

/* Match the ISP coefficient bounds after neutral-preserving row normalization. */
static inline bool film_shot_ccm_valid(const int16_t words[9])
{
    for(unsigned i=0;i<9;i+=3){
        int sum=words[i]+words[i+1]+words[i+2];
        if(sum<=0||words[i+i/3]<=0)return false;
        for(unsigned j=i;j<i+3;j++)if(words[j]<-8*sum||words[j]>8*sum)return false;
    }
    return true;
}

static inline bool film_shot_wb_valid(const uint8_t rgb[3])
{
    unsigned g=rgb[1];
    /* The all-one neutral is reserved for legacy, unmeasured DNGs. */
    return g && !(rgb[0]==1 && g==1 && rgb[2]==1) &&
        4u*rgb[0]>=g && rgb[0]<=4u*g && 4u*rgb[2]>=g && rgb[2]<=4u*g;
}

const char *film_status_name(FilmStatus status);
FilmStatus film_lut_load(FILE *file, FilmLut *out, unsigned *error_line);
FilmStatus film_lut_load_path(const char *path, FilmLut *out, unsigned *error_line);
bool film_lut_bypasses_raw_shoulder(const FilmLut *lut, const FilmRecipe *recipe);
void film_lut_free(FilmLut *lut);
bool film_lut_geometry_valid(const FilmLut *lut);
/* Fold partial creative LUT strength into the original lattice, not a resampled cube. */
FilmStatus film_lut_bake_blend(FilmLut *lut, const FilmProfile *profile);
#ifndef __3DS__
/* Best-effort persistent cache in a caller-selected directory. */
FilmStatus film_lut_cache_blend(FilmLut *, const FilmProfile *, const char *directory, bool *hit);
#endif
FilmRgb film_lut_sample(const FilmLut *lut, FilmRgb color);
FilmStatus film_profile_validate(const FilmProfile *profile);
FilmGrade film_grade_prepare(const FilmLut *lut, const FilmProfile *profile);
FilmRgb film_grade_pixel(FilmRgb color, const FilmGrade *grade);
FilmRgb film_grade(FilmRgb color, const FilmLut *lut, const FilmProfile *profile);
FilmRgb film_fit_chroma(FilmRgb color, float luma, float gain);
FilmDevelopGrade film_develop_grade_prepare(const FilmLut *lut, const FilmRecipe *recipe);
FilmStatus film_bake_output_grade(const FilmRecipe *,FilmOutputBake *);
FilmDevelopGrade film_develop_grade_prepare_baked(const FilmLut *,const FilmRecipe *,const FilmOutputBake *);
FilmRgb film_scene_grade_pixel(FilmRgb linear, const FilmDevelopGrade *grade);
FilmRgb film_develop_grade_pixel(FilmRgb color, const FilmDevelopGrade *grade);
float film_tone_limit(FilmToneControl control, float value);
FilmStatus film_camera_color_load(FILE *file, FilmCameraColor *out);
FilmRgb film_camera_color_apply(FilmRgb code, const FilmCameraColor *color);
float film_srgb_linear_luma(FilmRgb code);
FilmRgb film_srgb_add_halation(FilmRgb code, float energy);
FilmStatus film_white_balance_matrix(FilmWhiteBalance balance, float out[3][3]);
FilmRgb film_white_balance_apply(FilmRgb code, const float matrix[3][3]);
FilmRgb film_white_balance_swatch(int red, int blue);
/* 361 WB shift guide swatches at the current Kelvin, computed using only one
 * Kelvin adaptation matrix rather than 361 Planck/CIE integrations. */
FilmStatus film_white_balance_swatch_grid(unsigned kelvin,FilmRgb out[361]);
FilmStatus film_blackbody_white(unsigned kelvin, float xyz[3]);
FilmStatus film_profile_write(const char *path, const FilmProfile *profile);
FilmStatus film_profile_read(const char *path, FilmProfile *profile);

size_t film_image_bytes(unsigned width, unsigned height, FilmPixelFormat format);
FilmStatus film_image_alloc(FilmImage *out, unsigned width, unsigned height, FilmPixelFormat format);
void film_image_free(FilmImage *image);
FilmRgb film_decode_pixel(const FilmImage *image, unsigned x, unsigned y, FilmYuv yuv);
FilmYuvTransform film_yuv_transform(FilmYuv matrix, float saturation);
FilmStatus film_rgb24(const FilmImage *source, FilmYuv yuv, FilmImage *out);
FilmStatus film_crop_rect(unsigned width, unsigned height, FilmAspect aspect, FilmRect *out);
FilmStatus film_scaled_dims(unsigned width, unsigned height, FilmScale scale, unsigned *w, unsigned *h);
FilmStatus film_resize(const FilmImage *source, unsigned width, unsigned height, FilmFilter filter, FilmImage *out);
FilmStatus film_sharpen(FilmImage *image, int level);
FilmStatus film_sharpen_noise_aware(FilmImage *image, int level);
FilmStatus film_composition_rect(unsigned width, unsigned height, const FilmRecipe *recipe, FilmRect *out);
FilmStatus film_composition_percent(FilmRecipe *recipe, unsigned width, unsigned height, int direction);
FilmStatus film_composition_pan(FilmRecipe *recipe, unsigned width, unsigned height, int dx, int dy);
void film_composition_reset(FilmRecipe *recipe);
FilmStatus film_recipe_validate(const FilmRecipe *recipe);
uint32_t film_grain_seed(uint32_t seed,uint32_t crc,unsigned id);
FilmRecipe film_default_recipe(void);
FilmStatus film_develop(const FilmFrame *frame, const FilmLut *lut, FilmImage *out);
FilmStatus film_develop_with_options(const FilmFrame *frame, const FilmLut *lut,
                                     const FilmDevelopOptions *options, FilmImage *out);
FilmStatus film_develop_canvas(const FilmFrame *frame, const FilmLut *lut,
                               const FilmDevelopOptions *options, FilmDevelopCanvas *out);
void film_develop_canvas_free(FilmDevelopCanvas *canvas);
FilmStatus film_develop_canvas_render(const FilmDevelopCanvas *canvas, const FilmRecipe *recipe,
                                      const FilmDevelopOptions *options, bool full_preview, FilmImage *out);
FilmStatus film_develop_canvas_render_pair(const FilmDevelopCanvas *,const FilmRecipe *,
    const FilmDevelopOptions *,FilmImage *,FilmImage *);
void film_grain_adaptive(FilmImage *image, uint32_t seed, float amount, FilmScale scale, FilmGrain grain);
FilmStatus film_grain_profile_load(FILE *file, FilmGrainProfile *out);
FilmStatus film_grain_measured(FilmImage *image, uint32_t seed, float amount, const FilmGrainProfile *profile);

FilmStatus film_dng_write(const char *path,const FilmFrame *frame);
FilmStatus film_dng_read(FILE *file,FilmFrame *frame);
FilmStatus film_frame_write(const char *path, const FilmFrame *frame);
FilmStatus film_frame_read(const char *path, FilmFrame *frame);
FilmStatus film_jpeg_write(const char *path, const FilmImage *image, unsigned quality);
FilmStatus film_jpeg_write_new(const char *path, const FilmImage *image, unsigned quality);
FilmStatus film_jpeg_write_darkroom(const char *path, const FilmImage *image);
void film_frame_free(FilmFrame *frame);

FilmStatus film_mock_capture(FilmFrame *frame);
#endif
