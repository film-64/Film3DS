#include "darkroom.h"
#include "ui.h"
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
        "Grain size","Grain shadows","Grain midtones","Grain highlights","Grain backend","Denoise","RAW ISP","RAW curve","RAW shadows","RAW midtones","RAW highlights","RAW shoulder","RAW local exposure","save-lut"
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
    if(room->recipe.aspect!=r->aspect || room->recipe.scale!=r->scale || room->recipe.filter!=r->filter ||
       room->recipe.crop_percent!=r->crop_percent || room->recipe.crop_x!=r->crop_x ||
       room->recipe.crop_y!=r->crop_y || room->recipe.crop_positioned!=r->crop_positioned)
        film_image_free(&room->preview);
    room->recipe.aspect=r->aspect; room->recipe.scale=r->scale; room->recipe.filter=r->filter;
    room->recipe.crop_percent=r->crop_percent; room->recipe.crop_x=r->crop_x; room->recipe.crop_y=r->crop_y;
    room->recipe.crop_positioned=r->crop_positioned;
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

FilmStatus film_darkroom_prepare(const FilmDarkroomPreset *p, const FilmRawScene *scene,
                                 const FilmExposureMatrix *reference, FilmRecipe *recipe,
                                 FilmDevelopOptions *options)
{
    if (!p || !recipe || !options || (unsigned)p->grain >= FILM_GRAIN_COUNT) return FILM_INVALID;
    *recipe = p->recipe;
    *options = (FilmDevelopOptions){
        .adaptive_grain=true, .layered_grain=true, .grain=p->grain, .halation=p->halation,
        .grain_size=p->grain_size, .grain_shadow=p->grain_shadow,
        .grain_mid=p->grain_mid, .grain_highlight=p->grain_highlight,
        .raw_shadows=p->raw_shadows, .raw_midtones=p->raw_midtones,
        .raw_highlights=p->raw_highlights, .raw_shoulder=p->raw_shoulder,
        .raw_local=p->raw_local, .raw_local_limit=1.5f,
        /* RAW denoising already ran before demosaicing. */
        .chroma_denoise=scene ? 0 : p->chroma_denoise
    };
    if (!scene) return FILM_OK;
    if (p->shot_curve_mode == 3) return film_scene_meter(scene, &options->meter_ev);
    if (p->shot_curve_mode != 1) return FILM_OK;
    if (!reference || !reference->fitted) return FILM_STATE;
    return film_exposure_curve_apply(&reference->shot, recipe, options);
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
    if (!film_runtime_source_valid("film-darkroom/v1")) return FILM_STATE;
    room->failure_phase="color";
    FilmStatus status = film_develop_canvas(frame,lut,options,&room->canvas);
    return render_preview(room,&frame->recipe,options,status);
}

FilmStatus film_darkroom_scene_preview(FilmDarkroom *room,const FilmRawScene *scene,
    const FilmRecipe *recipe,const FilmLut *lut,const FilmDevelopOptions *options)
{
    if(!room||!scene||!recipe)return FILM_INVALID;
    film_darkroom_discard(room);
    if(!film_runtime_source_valid("film-darkroom-scene-preview/v1"))return FILM_STATE;
    /* Sensor calibration precedes the cached scene; never silently ignore it. */
    if(options&&(options->raw_isp||options->raw_denoise))return FILM_STATE;
    room->failure_phase="color";
    FilmStatus s=film_raw_scene_grade("film-raw-scene-grade/v1",scene,recipe,lut,options,&room->canvas);
    return render_preview(room,recipe,options,s);
}

FilmStatus film_darkroom_render_output(const char *source, FilmDarkroom *room, const FilmFrame *frame,
                                      const FilmRawScene *scene, const FilmLut *lut, const FilmDevelopOptions *options)
{
    if (!film_runtime_source_is(source, "film-darkroom-output-render/v1"))
        return FILM_STATE;
    if (!room || !frame) return FILM_INVALID;
    film_darkroom_discard(room);
    if (scene && options && (options->raw_isp||options->raw_denoise)) return FILM_STATE;
    FilmDevelopCanvas canvas = {0};
    room->failure_phase = "color";
    FilmStatus status = scene ? film_raw_scene_grade("film-raw-scene-grade/v1",scene,&frame->recipe,lut,options,&canvas) :
                                film_develop_canvas(frame,lut,options,&canvas);
    if (status == FILM_OK) {
        room->failure_phase = "render";
        status = film_develop_canvas_render(&canvas,&frame->recipe,options,false,&room->preview);
    }
    film_develop_canvas_free(&canvas);
    if (status == FILM_OK) room->failure_phase = NULL;
    return status;
}

FilmStatus film_darkroom_finish(FilmDarkroom *room, bool select_only, const char *path)
{
    if (!room || !room->preview.pixels) return FILM_STATE;
    FilmStatus status = FILM_OK;
    if (select_only) {
        struct stat existing;
        if (!film_runtime_source_valid("film-darkroom-save/v1")) status = FILM_STATE;
        else if (!path || !*path) status = FILM_INVALID;
        else if (stat(path, &existing) == 0) status = FILM_STATE;
        else if (errno != ENOENT) status = FILM_IO;
        else {
            status=film_jpeg_write_darkroom(path,&room->preview);
        }
    }
    film_darkroom_discard(room);
    return status;
}
