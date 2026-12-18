#include "darkroom.h"
#include "ui.h"
#include "roll.h"
#include "gray_capture.h"
#include "film_runtime_contract.h"

#include <errno.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>

const char *film_darkroom_label(FilmDarkroomRow row)
{
    static const char *const labels[] = {
        "Aspect ratio", "Composition", "Image size", "White balance", "WB shift", "Film sim", "Exposure", "Highlights",
        "Midtones", "Shadows", "Grain effect", "Grain type", "Color",
        "Sharpness", "LUT strength", "Resampling", "Halation",
        "Grain size","Grain shadows","Grain midtones","Grain highlights","Grain backend","Denoise","RAW ISP","RAW curve","RAW shadows","RAW midtones","RAW highlights","RAW shoulder","RAW local exposure","Grain noise budget","save-lut"
    };
    return (unsigned)row < DARKROOM_ROW_COUNT ? labels[row] : "";
}

void film_darkroom_select(FilmDarkroom *room, FilmDarkroomRow row)
{
    if (!room || (unsigned)row >= DARKROOM_ROW_COUNT) return;
    room->row = row;
    if (room->first_row > (unsigned)row) room->first_row = row;
    if ((unsigned)row >= room->first_row + FILM_DARKROOM_VISIBLE_ROWS)
        room->first_row = row + 1 - FILM_DARKROOM_VISIBLE_ROWS;
}

void film_darkroom_move(FilmDarkroom *room, int direction)
{
    if (!room || !direction) return;
    unsigned next = (room->row + DARKROOM_ROW_COUNT + (direction > 0 ? 1 : -1)) % DARKROOM_ROW_COUNT;
    film_darkroom_select(room, next);
}

bool film_darkroom_preset_confirm_right(uint32_t pressed, uint32_t right_directions)
{
    return (pressed & right_directions) && !(pressed & ~right_directions);
}

bool film_darkroom_adjust(FilmRecipe *r, FilmDarkroomRow row, int direction)
{
    if (!r || !direction) return false;
    int step = direction > 0 ? 1 : -1;
    FilmToneControl control;
    switch (row) {
    case DARKROOM_ASPECT:
        r->aspect = (r->aspect + 4 + step) % 4;
        film_composition_reset(r); return true;
    case DARKROOM_SIZE: r->scale = (r->scale + 3 + step) % 3; return true;
    case DARKROOM_RESAMPLING: r->filter = r->filter == FILM_BILINEAR ? FILM_BICUBIC : FILM_BILINEAR; return true;
    case DARKROOM_WB:
        if (!r->white_balance.kelvin) r->white_balance.kelvin=6500;
        else if (step<0 && r->white_balance.kelvin<=1000) r->white_balance.kelvin=0;
        else {
            int kelvin=(int)r->white_balance.kelvin+100*step;
            if (kelvin<1000) kelvin=1000;
            if (kelvin>10000) kelvin=10000;
            r->white_balance.kelvin=(unsigned)kelvin;
        }
        return true;
    case DARKROOM_EXPOSURE:
        r->input_tone.value[FILM_TONE_EV] = film_tone_limit(FILM_TONE_EV,
            (roundf(r->input_tone.value[FILM_TONE_EV] * 3) + step) / 3);
        return true;
    case DARKROOM_HIGHLIGHTS: control = FILM_TONE_HIGH; break;
    case DARKROOM_MIDTONES: control = FILM_TONE_MID; break;
    case DARKROOM_SHADOWS: control = FILM_TONE_SHADOWS; break;
    case DARKROOM_SATURATION:
        r->tone.value[FILM_TONE_SATURATION] = film_tone_limit(FILM_TONE_SATURATION,
            (roundf(r->tone.value[FILM_TONE_SATURATION] * 20) + step) / 20);
        return true;
    case DARKROOM_GRAIN_AMOUNT:
        r->grain_amount = fminf(1, fmaxf(0, (roundf(r->grain_amount * 10) + step) / 10));
        return true;
    case DARKROOM_STRENGTH:
        r->profile.strength = fminf(1, fmaxf(0, (roundf(r->profile.strength * 10) + step) / 10));
        return true;
    case DARKROOM_SHARPNESS:
        r->sharpness += step;
        if (r->sharpness < -5) r->sharpness = -5;
        if (r->sharpness > 5) r->sharpness = 5;
        return true;
    default: return false;
    }
    r->output_tone.value[control] = film_ui_curve_adjust(r->output_tone.value[control], step);
    return true;
}

bool film_darkroom_adjust_preset(FilmDarkroomPreset *p, FilmDarkroomRow row, int direction)
{
    if (!p || !direction) return false;
    int step = direction > 0 ? 1 : -1;
    switch (row) {
    case DARKROOM_GRAIN_KIND: p->grain = (p->grain + FILM_GRAIN_COUNT + step) % FILM_GRAIN_COUNT; break;
    case DARKROOM_GRAIN_BACKEND: p->grain_gpu = !p->grain_gpu; break;
    case DARKROOM_GRAIN_BUDGET: p->grain_noise_budget = !p->grain_noise_budget; break;
    case DARKROOM_HALATION: p->halation = !p->halation; break;
    case DARKROOM_GRAIN_SIZE: p->grain_size = fminf(4, fmaxf(.25f, p->grain_size + step*.25f)); break;
    case DARKROOM_GRAIN_SHADOW: p->grain_shadow = fminf(2, fmaxf(0, p->grain_shadow + step*.1f)); break;
    case DARKROOM_GRAIN_MID: p->grain_mid = fminf(2, fmaxf(0, p->grain_mid + step*.1f)); break;
    case DARKROOM_GRAIN_HIGH: p->grain_highlight = fminf(2, fmaxf(0, p->grain_highlight + step*.1f)); break;
    case DARKROOM_RAW_SHADOWS: p->raw_shadows = fminf(2.5f, fmaxf(-2.5f, p->raw_shadows + step*.5f)); break;
    case DARKROOM_RAW_MIDTONES: p->raw_midtones = fminf(2.5f, fmaxf(-2.5f, p->raw_midtones + step*.5f)); break;
    case DARKROOM_RAW_HIGHLIGHTS: p->raw_highlights = fminf(2.5f, fmaxf(-2.5f, p->raw_highlights + step*.5f)); break;
    case DARKROOM_RAW_SHOULDER: p->raw_shoulder = fminf(.95f, fmaxf(0, roundf(p->raw_shoulder*20 + step)/20)); break;
    case DARKROOM_RAW_LOCAL: p->raw_local = fminf(1, fmaxf(0, p->raw_local + step*.1f)); break;
    case DARKROOM_DENOISE: p->chroma_denoise = fminf(1, fmaxf(0, p->chroma_denoise + step*.1f)); break;
    default: return film_darkroom_adjust(&p->recipe, row, step);
    }
    return true;
}

void film_darkroom_discard(FilmDarkroom *room)
{
    if (!room) return;
    film_image_free(&room->preview);
    film_image_free(&room->composition_view);
    film_develop_canvas_free(&room->canvas);
}

bool film_darkroom_geometry_row(FilmDarkroomRow row)
{
    return row==DARKROOM_ASPECT || row==DARKROOM_COMPOSITION || row==DARKROOM_SIZE || row==DARKROOM_RESAMPLING;
}

void film_darkroom_update_geometry(FilmDarkroom *room, const FilmRecipe *r)
{
    /* Geometry edits move the frame on the full original view. They never
     * render or allow an outdated final crop to be saved. A or SELECT rebuilds it. */
    if(room->preview.pixels &&
       (room->recipe.aspect!=r->aspect || room->recipe.scale!=r->scale || room->recipe.filter!=r->filter ||
        room->recipe.crop_percent!=r->crop_percent || room->recipe.crop_x!=r->crop_x ||
        room->recipe.crop_y!=r->crop_y || room->recipe.crop_positioned!=r->crop_positioned))
        film_image_free(&room->preview);
}

FilmStatus film_darkroom_pan(FilmRecipe *r, unsigned w, unsigned h, int dx, int dy, bool circle)
{
    int step=circle?10:1;
    return film_composition_pan(r,w,h,(dx>0?step:dx<0?-step:0),(dy>0?step:dy<0?-step:0));
}

FilmDarkroomInput film_darkroom_input(FilmDarkroom *room, uint32_t keys, uint32_t select_key)
{
    if (!room || !room->preview.pixels || !keys) return DARKROOM_INPUT_NONE;
    if (select_key && keys == select_key) return DARKROOM_INPUT_SAVE;
    film_darkroom_discard(room);
    return DARKROOM_INPUT_CONTINUE;
}

FilmStatus film_darkroom_bake(const FilmDarkroomPreset *preset,FilmDarkroomBake *out)
{
    if(!out)return FILM_INVALID;
    out->curve.ready=false;
    out->white.ready=false;
    out->output.ready=false;
    if(film_darkroom_preset_validate(preset)!=FILM_OK)return FILM_INVALID;
    /* A captured-reference fit is shot-specific and cannot be baked here. */
    if(preset->shot_curve_mode!=1){
        FilmStatus status=film_bake_scene_curve(&out->curve,
            preset->raw_shadows,preset->raw_midtones,preset->raw_highlights);
        if(status!=FILM_OK)return status;
    }
    FilmStatus status=film_bake_creative_white(&out->white,preset->recipe.white_balance);
    if(status==FILM_OK)status=film_bake_output_grade(&preset->recipe,&out->output);
    if(status!=FILM_OK)out->curve.ready=out->white.ready=false;
    return status;
}

void film_darkroom_use_bake(const FilmDarkroomBake *bake,FilmDevelopOptions *options)
{
    if(!options)return;
    options->curve_cache=bake&&bake->curve.ready?&bake->curve:NULL;
    options->output_bake=bake&&bake->output.ready?&bake->output:NULL;
    options->white_balance_cache=bake&&bake->white.ready?&bake->white:NULL;
}

FilmStatus film_darkroom_prepare(const FilmDarkroomPreset *p, const FilmRawScene *scene,
                                 const FilmExposureMatrix *reference, FilmRecipe *recipe,
                                 FilmDevelopOptions *options)
{
    if(!recipe||!options||film_darkroom_preset_validate(p)!=FILM_OK)return FILM_INVALID;
    FilmRecipe selected=p->recipe;
    FilmDevelopOptions resolved= (FilmDevelopOptions){
        .adaptive_grain=true, .layered_grain=true, .grain=p->grain, .halation=p->halation,
        .grain_noise_budget=scene && p->grain_noise_budget,
        .grain_size=p->grain_size, .grain_shadow=p->grain_shadow,
        .grain_mid=p->grain_mid, .grain_highlight=p->grain_highlight,
        .raw_shadows=p->raw_shadows, .raw_midtones=p->raw_midtones,
        .raw_highlights=p->raw_highlights, .raw_shoulder=p->raw_shoulder,
        .raw_local=p->raw_local, .raw_local_limit=1.5f,
        /* RAW denoising already ran before demosaicing. */
        .chroma_denoise=scene ? 0 : p->chroma_denoise
    };
    FilmStatus status=FILM_OK;
    if(scene&&p->shot_curve_mode==3)status=film_scene_meter(scene,&resolved.meter_ev);
    if(scene&&p->shot_curve_mode==1)
        status=reference&&reference->fitted?film_exposure_curve_apply(&reference->shot,&selected,&resolved):FILM_STATE;
    if(status==FILM_OK){
        *recipe=selected;
        *options=resolved;
    }
    return status;
}

static FilmStatus render_preview(FilmDarkroom *room,const FilmRecipe *recipe,
                                 const FilmDevelopOptions *options,FilmStatus status)
{
    if (status==FILM_OK) {room->failure_phase="render";
        status=film_develop_canvas_render_pair(&room->canvas,recipe,options,&room->composition_view,&room->preview);}
    if (status == FILM_OK) {
        room->failure_phase=NULL;
        room->recipe=*recipe;
    } else film_darkroom_discard(room);
    return status;
}

FilmStatus film_darkroom_preview(FilmDarkroom *room, const FilmFrame *frame,
                                 const FilmLut *lut, const FilmDevelopOptions *options)
{
    if (!room || !frame) return FILM_INVALID;
    film_darkroom_discard(room);
    room->failure_phase="color";
    FilmStatus status = film_develop_canvas(frame,lut,options,&room->canvas);
    return render_preview(room,&frame->recipe,options,status);
}

FilmStatus film_darkroom_scene_preview(FilmDarkroom *room,const FilmRawScene *scene,
    const FilmRecipe *recipe,const FilmLut *lut,const FilmDevelopOptions *options)
{
    if(!room||!scene||!recipe)return FILM_INVALID;
    film_darkroom_discard(room);
    /* Sensor calibration precedes the cached scene; never silently ignore it. */
    if(options&&(options->raw_isp||options->raw_denoise||options->raw_recover_highlights))return FILM_STATE;
    room->failure_phase="color";
    FilmStatus s=film_raw_scene_grade(scene,recipe,lut,options,&room->canvas);
    return render_preview(room,recipe,options,s);
}

FilmStatus film_darkroom_render_output_observed(FilmDarkroom *room,const FilmFrame *frame,
    const FilmRawScene *scene,const FilmLut *lut,const FilmDevelopOptions *options,
    FilmDarkroomCanvasObserver observe,void *context)
{
    if (!room || !frame) return FILM_INVALID;
    film_darkroom_discard(room);
    if (scene && options && (options->raw_isp||options->raw_denoise||options->raw_recover_highlights)) return FILM_STATE;
    FilmDevelopCanvas canvas = {0};
    room->failure_phase = "color";
    FilmStatus status = scene ? film_raw_scene_grade(scene,&frame->recipe,lut,options,&canvas) :
                                film_develop_canvas(frame,lut,options,&canvas);
    if (status == FILM_OK) {
        if(observe)observe(&canvas,context);
        room->failure_phase = "render";
        status = film_develop_canvas_render(&canvas,&frame->recipe,options,false,&room->preview);
    }
    film_develop_canvas_free(&canvas);
    if (status == FILM_OK) room->failure_phase = NULL;
    return status;
}

FilmStatus film_darkroom_render_output(FilmDarkroom *room,const FilmFrame *frame,
    const FilmRawScene *scene,const FilmLut *lut,const FilmDevelopOptions *options)
{
    return film_darkroom_render_output_observed(room,frame,scene,lut,options,NULL,NULL);
}

FilmStatus film_darkroom_finish(FilmDarkroom *room, bool select_only, const char *path)
{
    if (!room || !room->preview.pixels) return FILM_STATE;
    FilmStatus status = FILM_OK;
    if (select_only) {
        struct stat existing;
        if (!path || !*path) status = FILM_INVALID;
        else if (stat(path, &existing) == 0) status = FILM_STATE;
        else if (errno != ENOENT) status = FILM_IO;
        else {
            status=film_jpeg_write_darkroom(path,&room->preview);
        }
    }
    film_darkroom_discard(room);
    return status;
}

void film_darkroom_apply_raw_curve_preset(FilmDarkroomPreset *settings,
                                          const FilmExposureMatrix *matrix, unsigned selected)
{
    const FilmExposureCurve *curve=selected?&matrix->shot:&matrix->neutral;
    FilmDevelopOptions options={0};
    if(film_exposure_curve_apply(curve,&settings->recipe,&options)!=FILM_OK)return;
    settings->raw_shadows=options.raw_shadows;
    settings->raw_midtones=options.raw_midtones;
    settings->raw_highlights=options.raw_highlights;
    settings->raw_shoulder=options.raw_shoulder;
    settings->raw_local=0;
    settings->shot_curve_mode=selected;
}

unsigned film_darkroom_scene_key(const FilmDarkroomPreset *preset)
{
    return preset->raw_calibration | ((unsigned)lroundf(100* preset->chroma_denoise)<<8);
}

static FilmStatus read_shot_reference(const char *previews, const FilmRollPair *pair, const FilmRawScene *scene, FilmExposureMatrix *out)
{
    if (pair->format != FILM_RAW10_RGGB) return FILM_STATE;
    FilmExposureMatrix reference = {0};
    FilmStatus status = film_exposure_matrix_read(previews,
        pair->id, pair->source_crc, &reference);
    if (status == FILM_OK && !reference.fitted) {
        FilmStatus gray = film_gray_pair_verify(previews,
                                               pair->id, pair->source_crc);
        if (gray != FILM_IO) return FILM_STATE;
        status = film_exposure_matrix_fit(&reference, scene);
    }
    if (status == FILM_OK) *out = reference;
    return status;
}

static FilmStatus raw_scene_input(const FilmFrame *frame, unsigned mode, float denoise,
                                  FilmRawIsp *isp, FilmDevelopOptions *input, const char **phase)
{
    *phase = "RAW input";
    if (!frame || frame->source.format != FILM_RAW10_RGGB ||
        !film_darkroom_isp_valid(mode) || !isfinite(denoise) || denoise < 0 || denoise > 1)
        return FILM_INVALID;

    *input = (FilmDevelopOptions){.raw_denoise = denoise};
    FilmStatus status = FILM_OK;
    if (mode == FILM_CCM_TRIAL) {
        *phase = "CCM trial";
        status = film_raw_ccm_trial(isp);
        input->raw_isp = isp;
    } else if (mode == FILM_REGISTER_WB || mode == FILM_SHOT_WB_ONLY) {
        bool strict = mode == FILM_REGISTER_WB;
        *phase = strict && frame->shot_wb[1] ? "Shot CCM unavailable" : "Shot WB unavailable";
        status = strict ? film_shot_isp(frame, isp) : film_shot_wb_isp(frame, isp);
        input->raw_isp = isp;
    }
    if (status == FILM_OK && denoise > 0 &&
        !film_raw_noise_supported(frame->exposure_words[2], frame->exposure_words[5])) {
        *phase = "RAW NR gain unavailable";
        return FILM_UNSUPPORTED;
    }
    return status;
}

static FilmStatus develop_raw_scene(const FilmFrame *frame, unsigned mode,
                                   const FilmDevelopOptions *input, FilmRawScene *out, const char **phase)
{
    *phase = "RAW scene";
    FilmStatus status = film_raw_frame_scene(frame, input, out);
    if (status == FILM_OK && mode == FILM_AUTO_BALANCE) {
        *phase = "Auto WB+CCM";
        status = film_scene_auto_balance(out);
    }
    if (status != FILM_OK) film_raw_scene_free(out);
    else *phase = NULL;
    return status;
}

FilmStatus film_darkroom_build_raw_scene(const FilmFrame *frame, unsigned mode, float denoise,
                                         bool recover_highlights, FilmRawScene *out, const char **failure_phase)
{
    const char *phase = "RAW scene target";
    FilmRawIsp isp;
    FilmDevelopOptions input;
    FilmStatus status = !out || out->pixels ? FILM_INVALID :
        raw_scene_input(frame, mode, denoise, &isp, &input, &phase);
    if (status == FILM_OK) {
        input.raw_recover_highlights = recover_highlights;
        status = develop_raw_scene(frame, mode, &input, out, &phase);
    }
    if (failure_phase) *failure_phase = phase;
    return status;
}

/* Validate the metadata before dropping a resident scene. Free its full-size
 * buffer before decoding to avoid keeping two linear scenes on the 3DS. */
static FilmStatus rebuild_raw_scene(const char *originals, const char *previews, FilmDarkroom *room,
                                    unsigned id, FilmRawScene *scene, unsigned calibration, float denoise,
                                    FilmRollPair *pair, FilmExposureMatrix *resident_reference)
{
    FilmFrame frame = {0};
    room->failure_phase = "RAW original";
    FilmStatus status = film_roll_open_original(originals, previews, id, &frame, pair);
    if (status != FILM_OK) return status;

    FilmRawIsp isp;
    FilmDevelopOptions input;
    status = raw_scene_input(&frame, calibration, denoise, &isp, &input, &room->failure_phase);
    if (status == FILM_OK) {
        if (resident_reference) *resident_reference = film_exposure_matrix_default();
        film_raw_scene_free(scene);
        status = develop_raw_scene(&frame, calibration, &input, scene, &room->failure_phase);
    }
    film_frame_free(&frame);
    return status;
}

FilmStatus film_darkroom_prepare_original(const char *originals, const char *previews,
    FilmDarkroom *room, unsigned id, FilmPixelFormat format, FilmRawScene *scene,
    unsigned *calibration, const FilmDarkroomPreset *settings,
    FilmExposureMatrix *resident_reference, FilmFrame *frame, FilmDevelopOptions *options)
{
    if(!room||!frame||!options||film_darkroom_preset_validate(settings)!=FILM_OK)return FILM_INVALID;
    bool raw = format == FILM_RAW10_RGGB;
    FilmRollPair pair = {0};
    FilmStatus status = FILM_OK;
    if (raw) {
        if (!scene || !calibration) return FILM_STATE;
        if (!film_darkroom_isp_valid(settings->raw_calibration)) return FILM_INVALID;
        unsigned isp_key = film_darkroom_scene_key(settings);
        if (!scene->pixels || *calibration != isp_key) {
            status = rebuild_raw_scene(originals, previews, room, id, scene, settings->raw_calibration,
                                       (isp_key >> 8) * .01f, &pair, resident_reference);
            if (status == FILM_OK) *calibration = isp_key;
        }
    } else status = film_roll_open_original(originals, previews, id, frame, &pair);
    FilmExposureMatrix reference = resident_reference ? *resident_reference : film_exposure_matrix_default();
    bool shot = raw && settings->shot_curve_mode == 1;
    bool grain = settings->recipe.grain_amount > 0;
    if (status == FILM_OK && raw && pair.id != id && (grain || (shot && !reference.fitted))) {
        status = film_roll_pair_index(previews, id, &pair);
        if (status != FILM_OK && !grain) {
            room->failure_phase = "Shot reference";
            status = FILM_STATE;
        }
    }
    if (status == FILM_OK) {
        if (shot && !reference.fitted) status = read_shot_reference(previews, &pair, scene, &reference);
        if (status == FILM_OK)
            status = film_darkroom_prepare(settings, raw ? scene : NULL, &reference, &frame->recipe, options);
        if (shot && status != FILM_OK) room->failure_phase = "Shot reference";
        if (shot && status == FILM_OK && resident_reference) *resident_reference = reference;
    }
    if (status == FILM_OK && grain) {
        if (raw) {
            char original[512];
            status = film_roll_original_path(original, sizeof original, originals, id);
            if (status == FILM_OK)
                status = film_grain_seed_resolve(original, pair.source_crc, id,
                    frame->recipe.grain_seed, &frame->recipe.grain_seed);
            if (status != FILM_OK) room->failure_phase = "Grain seed record";
        } else frame->recipe.grain_seed = film_grain_seed(frame->recipe.grain_seed, pair.source_crc, id);
    }
    return status;
}

FilmStatus film_darkroom_finish_versioned(FilmDarkroom *room, const char *directory,
                                           unsigned id, char *saved_name, size_t capacity)
{
    if (!room || !directory || !*directory || !id || id > FILM_ROLL_MAX_PHOTOS ||
        !saved_name || capacity < FILM_ROLL_EXPORT_NAME_BYTES) return FILM_INVALID;
    char filename[FILM_ROLL_EXPORT_NAME_BYTES], path[512];
    size_t n = strlen(directory);
    const char *separator = directory[n-1] == '/' ? "" : "/";
    struct stat existing;
    for (unsigned revision = 1; revision <= FILM_ROLL_MAX_PHOTOS; ++revision) {
        snprintf(filename, sizeof filename, "R%04u-%04u.JPG", id, revision);
        int length = snprintf(path, sizeof path, "%s%s%s", directory, separator, filename);
        if (length < 0 || (size_t)length >= sizeof path) return FILM_INVALID;
        if (stat(path, &existing) == 0) continue;
        if (errno != ENOENT) return FILM_IO;
        FilmStatus status = film_darkroom_finish(room, true, path);
        if (status == FILM_OK) memcpy(saved_name, filename, sizeof filename);
        return status;
    }
    return FILM_STATE;
}
