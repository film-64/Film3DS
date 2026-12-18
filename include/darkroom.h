#ifndef FILM_DARKROOM_H
#define FILM_DARKROOM_H
#include "film.h"
#include "exposure_matrix.h"

typedef enum {
    DARKROOM_ASPECT, DARKROOM_COMPOSITION, DARKROOM_SIZE, DARKROOM_WB, DARKROOM_WB_SHIFT, DARKROOM_LOOK, DARKROOM_EXPOSURE,
    DARKROOM_HIGHLIGHTS, DARKROOM_MIDTONES, DARKROOM_SHADOWS, DARKROOM_GRAIN_AMOUNT,
    DARKROOM_GRAIN_KIND, DARKROOM_SATURATION, DARKROOM_SHARPNESS,
    DARKROOM_STRENGTH, DARKROOM_RESAMPLING, DARKROOM_HALATION,
    DARKROOM_GRAIN_SIZE,DARKROOM_GRAIN_SHADOW,DARKROOM_GRAIN_MID,DARKROOM_GRAIN_HIGH,DARKROOM_GRAIN_BACKEND,DARKROOM_DENOISE,DARKROOM_RAW_CALIBRATION,DARKROOM_RAW_CURVE,DARKROOM_RAW_SHADOWS,DARKROOM_RAW_MIDTONES,DARKROOM_RAW_HIGHLIGHTS,DARKROOM_RAW_SHOULDER,DARKROOM_RAW_LOCAL,DARKROOM_GRAIN_BUDGET,DARKROOM_SAVE_PRESET,DARKROOM_ROW_COUNT
} FilmDarkroomRow;

/* Persisted F3DP IDs 1 and 2 are retired. Never reuse them. */
enum { FILM_CCM_TRIAL=3, FILM_REGISTER_WB=5, FILM_AUTO_BALANCE=6, FILM_SHOT_WB_ONLY=7 };
static inline bool film_darkroom_isp_valid(unsigned profile)
{
    return profile==0 || profile==FILM_CCM_TRIAL || profile==FILM_REGISTER_WB || profile==FILM_AUTO_BALANCE || profile==FILM_SHOT_WB_ONLY;
}

typedef struct {
    FilmRecipe recipe;
    FilmGrain grain;
    bool halation, grain_gpu, grain_noise_budget;
    unsigned raw_calibration, shot_curve_mode;
    float grain_size, grain_shadow, grain_mid, grain_highlight, chroma_denoise;
    float raw_shadows, raw_midtones, raw_highlights, raw_shoulder, raw_local;
} FilmDarkroomPreset;

/* Immutable per-preset work, never shot WB/CCM, EV, LUT assets or noise. */
typedef struct {
    FilmSceneCurve curve;
    FilmCreativeWhite white;
    FilmOutputBake output;
} FilmDarkroomBake;
FilmStatus film_darkroom_bake(const FilmDarkroomPreset *,FilmDarkroomBake *);
void film_darkroom_use_bake(const FilmDarkroomBake *,FilmDevelopOptions *);

/* Resolve a preset without borrowing UI state. A NULL scene denotes native RGB/YUV.
 * Backend callbacks and file-backed resources are supplied by the caller afterwards. */
FilmStatus film_darkroom_prepare(const FilmDarkroomPreset *, const FilmRawScene *,
                                 const FilmExposureMatrix *, FilmRecipe *, FilmDevelopOptions *);
/* Build an immutable full-size RAW scene, shared by the device and host.
 * out must be empty. failure_phase may be NULL; any returned string is static. */
FilmStatus film_darkroom_build_raw_scene(const FilmFrame *, unsigned isp_mode, float denoise,
                                         bool recover_highlights, FilmRawScene *out, const char **failure_phase);
void film_darkroom_apply_raw_curve_preset(FilmDarkroomPreset *, const FilmExposureMatrix *, unsigned selected);
unsigned film_darkroom_scene_key(const FilmDarkroomPreset *);
FilmDarkroomPreset film_darkroom_preset_default(void);
FilmStatus film_darkroom_preset_validate(const FilmDarkroomPreset *);
void film_darkroom_preset_normalize(FilmDarkroomPreset *);
bool film_darkroom_preset_is_default(const FilmDarkroomPreset *);
typedef struct {
    const char *preset_write_stage;
    int system_error;
    uint32_t preset_fs_result;
} FilmPresetWriteDetail;
FilmStatus film_darkroom_preset_write(const char *, const FilmDarkroomPreset *, FilmPresetWriteDetail *);
FilmStatus film_darkroom_preset_read(const char *, FilmDarkroomPreset *);
/* Do not substitute defaults when both named slots are absent. */
FilmStatus film_darkroom_preset_read_required(const char *,FilmDarkroomPreset *);
bool film_darkroom_preset_confirm_right(uint32_t pressed, uint32_t right_directions);

enum { FILM_DARKROOM_VISIBLE_ROWS = 7, FILM_DARKROOM_ROW_Y = 51, FILM_DARKROOM_ROW_HEIGHT = 18 };

typedef struct {
    FilmDarkroomRow row;
    unsigned first_row;
    FilmImage preview, composition_view;
    FilmDevelopCanvas canvas;
    FilmRecipe recipe; /* Recipe of the last successful preview, valid with composition_view. */
    bool wb_editor;
    FilmWhiteBalance pending_wb;
    const char *failure_phase;
} FilmDarkroom;
/* Prepare verified source and recipe before attaching platform rendering resources.
 * A non-NULL resident_reference is reset only when rebuilding the resident scene. */
FilmStatus film_darkroom_prepare_original(const char *originals, const char *previews,
    FilmDarkroom *room, unsigned id, FilmPixelFormat format, FilmRawScene *scene,
    unsigned *calibration, const FilmDarkroomPreset *settings,
    FilmExposureMatrix *resident_reference, FilmFrame *frame, FilmDevelopOptions *options);
typedef enum { DARKROOM_INPUT_NONE, DARKROOM_INPUT_SAVE, DARKROOM_INPUT_CONTINUE } FilmDarkroomInput;

const char *film_darkroom_label(FilmDarkroomRow row);
void film_darkroom_select(FilmDarkroom *room, FilmDarkroomRow row);
void film_darkroom_move(FilmDarkroom *room, int direction);
bool film_darkroom_adjust_preset(FilmDarkroomPreset *, FilmDarkroomRow, int direction);
bool film_darkroom_adjust(FilmRecipe *recipe, FilmDarkroomRow row, int direction);
bool film_darkroom_geometry_row(FilmDarkroomRow row);
/* Invalidate only the output crop when its geometry differs from the rendered recipe. */
void film_darkroom_update_geometry(FilmDarkroom *room, const FilmRecipe *recipe);
FilmStatus film_darkroom_pan(FilmRecipe *recipe, unsigned w, unsigned h, int dx, int dy, bool circle);
/* A preview owns output pixels plus a full-frame composition view. It never
 * writes a file or calls a camera. A fast RAW preview needs a full-size output
 * render before JPEG encoding. */
FilmStatus film_darkroom_preview(FilmDarkroom *room, const FilmFrame *frame,
                                 const FilmLut *lut, const FilmDevelopOptions *options);
FilmStatus film_darkroom_scene_preview(FilmDarkroom *,const FilmRawScene *,const FilmRecipe *,
                                      const FilmLut *,const FilmDevelopOptions *);
/* Build only the full-quality output crop for the caller to encode. */
FilmStatus film_darkroom_render_output(FilmDarkroom *, const FilmFrame *,
                                      const FilmRawScene *, const FilmLut *, const FilmDevelopOptions *);
/* Read-only synchronous diagnostic: the RGB16 canvas is borrowed until the
 * callback returns; it must not mutate or retain any canvas storage. */
typedef void (*FilmDarkroomCanvasObserver)(const FilmDevelopCanvas *,void *);
FilmStatus film_darkroom_render_output_observed(FilmDarkroom *,const FilmFrame *,
    const FilmRawScene *,const FilmLut *,const FilmDevelopOptions *,FilmDarkroomCanvasObserver,void *);

void film_darkroom_discard(FilmDarkroom *room);
/* Non-SELECT input releases the preview and continues normal key dispatch. */
FilmDarkroomInput film_darkroom_input(FilmDarkroom *room, uint32_t keys, uint32_t select_key);
/* Only SELECT alone saves. Any other key discards, then retains its normal action.
 * The preview is released after either result, including a failed save. */
FilmStatus film_darkroom_finish(FilmDarkroom *room, bool select_only, const char *path);
/* Encode the current preview to the first unused Rxxxx-yyyy.JPG revision.
 * The original and existing JPEGs are never replaced. Return the name on success only. */
FilmStatus film_darkroom_finish_versioned(FilmDarkroom *, const char *directory, unsigned id,
                                           char *saved_name, size_t capacity);
#endif
