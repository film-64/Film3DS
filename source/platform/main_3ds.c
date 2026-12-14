#include "debug.h"
#include "platform_camera.h"
#include "platform_develop.h"
#include "platform_qa.h"
#include "ui.h"
#include "darkroom.h"
#include "roll.h"
#include "raw_darkroom.h"
#include "raw_capture.h"
#include "exposure_matrix.h"
#include "camera_dr.h"
#include "gray_capture.h"
#include "layered_grain.h"
#include "preview_texture.h"
#include "lut_catalog.h"
#include "debug_mode.h"

#include <3ds.h>
#include <citro2d.h>
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define ROOT "sdmc:/3ds/Film3DS/"
#define LOGS ROOT "log/"
#define ROLLS ROOT "rolls/"
#define EXPORTS ROOT "exports/"
#define PREVIEWS ROOT "previews/"
#define LUTS ROOT "luts/"
#define RAWS ROOT "raw/"
#define PACKED_LUTS "romfs:/luts/"
#define VIRTUAL_PHOTOS 3u
#define MAX_PHOTOS FILM_ROLL_MAX_PHOTOS

enum { PREVIEW_TEX_SIDE = 256, PREVIEW_TEX_ROWS = 192 };
enum { ROLL_TEX_SIDE = 64, ROLL_TEX_ROWS = 48, ROLL_VISIBLE_TEXTURES = FILM_ROLL_COLUMNS * FILM_ROLL_ROWS };
enum { PRESET_COUNT = 3, JPEG_NAME_BYTES = FILM_ROLL_EXPORT_NAME_BYTES };
enum { HEADER_X = 10, HEADER_Y = 5, HEADER_HEIGHT = 25,
       PRESET_TAB_WIDTH = 40, ROLL_TAB_WIDTH = 61, ROLL_ID_X = 252 };

typedef FilmLook Look;

typedef struct {
    Thread thread;
    Handle completion;
    FilmFrame frame;
    const char *capture_mode;
    unsigned id;
    uint64_t shutter_tick;
    unsigned timed_exposure_mode, timed_zoom;
    FilmRawCaptureResult acquisition;
    FilmRollSaveResult result;
    FilmExposureMatrix matrix;
    FilmGrayPair gray_pair;
    FilmShutterIntent shutter_intent;
    FilmStatus reference_status;
    int expected_step;
} CaptureSave;

typedef struct {
    C3D_Tex texture;
    size_t id; /* RAW photo ID or one-based JPG catalog position. */
    bool allocated, ready;
} RollThumbnail;

typedef struct {
    char name[JPEG_NAME_BYTES];
    bool marked;
} RollExport;

typedef struct {
    FilmUi ui;
    FilmDarkroomPreset settings, presets[PRESET_COUNT], batch_preset;
    FilmSceneCurve curves[PRESET_COUNT];
    FilmStatus preset_status[PRESET_COUNT];
    FilmRecipe saved_recipe;
    unsigned darkroom_preset, roll_preset;
    bool preset_confirm, batch_develop;
    bool roll_jpg;
    char roll_file_name[20];
    char pending_export_name[JPEG_NAME_BYTES];
    RollExport *exports;
    size_t export_count, export_selection, export_first;
    size_t marked_export_count, export_delete_count;
    unsigned darkroom_id;
    bool darkroom_ready;
    FilmDebugMode debug;
    const Look *capture_look;
    float capture_strength;
    FilmCamera camera;
    FilmCameraAutoState camera_auto;
    FilmAeMetering metering;
    FilmAeRegion ae_region; /* requested native VGA metering rectangle */
    FilmYuv camera_yuv;
    C3D_Tex texture;
    RollThumbnail thumbnails[ROLL_VISIBLE_TEXTURES];
    unsigned image_width, image_height,roll_preview_id;
    FilmPixelFormat roll_preview_format;
    FilmAspect saved_aspect;
    C2D_TextBuf text;
    FILE *log;
    uint16_t photos[MAX_PHOTOS];
    unsigned count, next_number;
    CaptureSave save;
    Look *luts;
    unsigned lut_count;
    FilmLut preview_lut; /* reusable parsed LUT; no reload for every WB/Color edit */
    char preview_lut_key[64];
    bool darkroom_preview_fast;
    char status[96];
    char y2r_status[64];
    const char *probe_title;
    char probe_rows[6][72];
    bool live;
    bool preview_failed;
    bool camera_controls;
    bool camera_toolbar;
    FilmDarkroom room;
    FilmRoll roll;
    FilmRollDecode roll_decode;
    FilmRawScene decoded_scene;
    unsigned decoded_id,decoded_calibration;
    FilmRecipe decoded_recipe;
    FilmExposureMatrix shot_matrix;
    unsigned source_width, source_height;
    FilmGrainTexture grain_texture;
    bool grain_reference[FILM_GRAIN_COUNT];
    unsigned control;
    int camera_values[FILM_CAM_CONTROL_COUNT];
    FilmCameraStability stability;
    unsigned dr_mode;
    float preview_highlights;
    int applied_exposure;
    bool manual_applied;
    uint64_t preview_period;
    unsigned preview_frames, preview_fps;
    uint64_t last_native_frame_ms;
} App;

static App app;
static const char *const preset_paths[PRESET_COUNT] = {NULL, ROOT "preset-2.f3dp", ROOT "preset-3.f3dp"};
static const char *const aspect_names[] = {"4:3", "3:2", "1:1", "16:9"};
static const char *const scale_names[] = {"Native", "1.5x", "2x"};
static const char *const sensors[] = {"SIM", "REAR1", "REAR2", "FRONT"};
static const char *const grain_names[] = {"Fine", "Medium", "Coarse"};
static const char *const grain_stock_names[] = {"PAN F+ 50", "Pan 400", "Delta 3200"};
static const char *const grain_paths[] = {"romfs:/grain/fine.f3g", "romfs:/grain/medium.f3g", "romfs:/grain/coarse.f3g"};
static const Look legacy_look = {.directory=ROOT,.name="look.cube",.key="look.cube"};
static const char *const control_names[] = {
    [FILM_CAM_EXPOSURE] = "Manual exposure", [FILM_CAM_EXPOSURE_MODE] = "Exposure mode",
    [FILM_CAM_EV_COMP] = "Exposure compensation", [FILM_CAM_WB] = "White balance",
    [FILM_CAM_CONTRAST] = "Contrast", [FILM_CAM_SATURATION] = "Saturation",
    [FILM_CAM_SHARPNESS] = "Sharpness step"
};
static void update_status(const char *operation, FilmStatus status, uint32_t result);

static void reset_exposure_tracking(void)
{
    app.stability=(FilmCameraStability){0};
}

static void reset_preview_tracking(void)
{
    app.preview_period = 0;
    app.preview_frames = app.preview_fps = 0;
    app.last_native_frame_ms = 0;
    reset_exposure_tracking();
}

static FilmStatus load_camera_color(uint32_t sensor, FilmCameraColor *color, const FilmCameraColor **selected)
{
    static const char *const paths[] = {NULL, ROOT "rear1.rgbmat", ROOT "rear2.rgbmat", ROOT "front.rgbmat"};
    if (!sensor || sensor >= sizeof paths / sizeof paths[0]) return FILM_OK;
    FILE *file = fopen(paths[sensor], "r");
    if (!file) return errno == ENOENT ? FILM_OK : FILM_IO;
    FilmStatus status = film_camera_color_load(file, color);
    fclose(file);
    if (status == FILM_OK) *selected = color;
    return status;
}

enum { CAMERA_METERING = FILM_CAM_CONTROL_COUNT };
static const char *const metering_names[] = {"Global", "Center"};
static const unsigned camera_options[] = {
    FILM_CAM_EXPOSURE_MODE, FILM_CAM_EV_COMP, FILM_CAM_EXPOSURE, CAMERA_METERING
};

static FilmStatus apply_exposure(int step)
{
    FilmStatus status = film_camera_preview_stop(&app.camera);
    if (status == FILM_OK) status = film_camera_set_control(&app.camera, FILM_CAM_EXPOSURE, step);
    film_log(app.log, "film-camera-exposure/v1", status, app.camera.last_result);
    if (status == FILM_OK) reset_preview_tracking();
    return status;
}

static bool native_controls_ready(void)
{
    return app.live && app.camera.sensor == FILM_CAMERA_REAR1 &&
           app.camera.exposure_mode == FILM_EXPOSURE_NATIVE_AE && !app.save.thread;
}

static const char *const dr_names[]={"DR100","DR200","DR400","AUTO"};

static void set_view_exposure(int button)
{
    FilmCamera *c=&app.camera;
    if(!native_controls_ready()||!film_runtime_source_valid("film-camera-dr/v1"))return;
    bool unlock=button<0&&c->ae_locked;
    if(!unlock&&(!app.last_native_frame_ms||!c->preview_ready||!app.stability.preview_valid||
        osGetTime()-app.last_native_frame_ms>2500)){
        snprintf(app.status,sizeof app.status,"Wait for live preview");
        return;
    }
    FilmStatus s;
    if(button<0){
        s=film_camera_set_ael(c,!unlock,app.ae_region);
    }else{
        if(c->ae_locked){snprintf(app.status,sizeof app.status,"Unlock AE first");return;}
        if(button>3)return;
        unsigned strength=film_dr_select((unsigned)button,app.preview_highlights);
        int level=film_dr_level(app.camera_values[FILM_CAM_EV_COMP],strength);
        s=film_camera_configure_native_ae(c,level,app.ae_region);
        if(s==FILM_OK)app.dr_mode=(unsigned)button;
    }
    app.live=c->initialized;
    app.preview_failed=!app.live;
    reset_preview_tracking();
    if(s!=FILM_OK)update_status(button<0?"AE lock":"DR",s,c->last_result);
    else snprintf(app.status,sizeof app.status,"%s   %s   Native %+d",
        c->ae_locked?"AE-L":"AE",dr_names[app.dr_mode],c->native_ae_level);
}

static void select_metering(FilmAeMetering metering)
{
    if (!native_controls_ready() || app.camera.zoom != 1) {
        snprintf(app.status, sizeof app.status, "Metering requires Native AE at 1x");
        return;
    }
    if (metering == app.metering) {
        snprintf(app.status, sizeof app.status, "%s",
                 metering == FILM_AE_CENTER ? "Center is the smallest window" : "Global is the largest window");
        return;
    }
    FilmAeRegion region = film_ae_metering_region(metering);
    if(app.camera.ae_locked){
        app.ae_region=region;
        app.metering=metering;
        snprintf(app.status,sizeof app.status,"Metering applies on unlock");
        return;
    }
    FilmStatus status = film_camera_configure_native_ae(&app.camera,
        app.camera.native_ae_level, region);
    if (status == FILM_OK) {
        app.ae_region = region;
        app.metering = metering;
        reset_preview_tracking();
    }
    app.live = app.camera.initialized;
    app.preview_failed = !app.live;
    if (status != FILM_OK) {
        snprintf(app.status, sizeof app.status, "%s metering rejected (%s)%s", metering_names[metering],
                 film_status_name(status), app.live ? "" : "; camera unavailable");
        film_log(app.log, app.status, status, app.camera.last_result);
    } else update_status("Metering", status, app.camera.last_result);
}

static void adjust_camera(int change)
{
    if (!change) return;
    if (app.control == CAMERA_METERING) {
        select_metering((app.metering + FILM_AE_METER_COUNT + change) % FILM_AE_METER_COUNT);
        return;
    }
    FilmExposureMode mode = (FilmExposureMode)app.camera_values[FILM_CAM_EXPOSURE_MODE];
    if (!app.live || app.save.thread || app.camera.sensor != FILM_CAMERA_REAR1) {
        snprintf(app.status, sizeof app.status, "Exposure controls require REAR1");
        return;
    }
    if ((app.control == FILM_CAM_EXPOSURE && mode != FILM_EXPOSURE_MANUAL) ||
        (app.control == FILM_CAM_EV_COMP && mode != FILM_EXPOSURE_NATIVE_AE)) {
        snprintf(app.status, sizeof app.status, "Select the matching exposure mode");
        return;
    }
    if(app.camera.ae_locked||app.dr_mode){
        snprintf(app.status,sizeof app.status,"%s",app.camera.ae_locked?"Unlock AE first":"Select DR100 first");
        return;
    }
    int value = app.camera_values[app.control] + change;
    int low = app.control == FILM_CAM_EXPOSURE_MODE ? 0 :
        app.control == FILM_CAM_EXPOSURE ? FILM_MANUAL_EXPOSURE_MIN : FILM_EXPOSURE_MIN;
    int high = app.control == FILM_CAM_EXPOSURE_MODE ? FILM_EXPOSURE_MANUAL :
        app.control == FILM_CAM_EXPOSURE ? FILM_MANUAL_EXPOSURE_MAX : FILM_EXPOSURE_MAX;
    if (value < low || value > high) return;

    FilmStatus status;
    if (app.control == FILM_CAM_EXPOSURE_MODE) {
        status = film_camera_select_exposure_mode(&app.camera, (FilmExposureMode)value,
            app.camera_values[FILM_CAM_EV_COMP], app.ae_region, app.log);
    } else if (app.control == FILM_CAM_EV_COMP) {
        status = film_camera_configure_native_ae(&app.camera, value, app.ae_region);
    } else {
        if (!app.camera.exposure.ready) {
            snprintf(app.status, sizeof app.status, "%s", app.camera.exposure.failed ?
                     "Manual gain lock failed" : "Manual gain settling");
            return;
        }
        status = apply_exposure(value);
    }
    app.live = app.camera.initialized;
    app.preview_failed = !app.live;
    if (status == FILM_OK) {
        app.camera_values[app.control] = value;
        reset_preview_tracking();
        app.camera_auto = film_camera_auto_state(&app.camera);
        update_status(app.control == FILM_CAM_EXPOSURE ? "Manual SETTLING" : control_names[app.control],
                      status, app.camera.last_result);
    } else if (app.control == FILM_CAM_EV_COMP) {
        snprintf(app.status, sizeof app.status, "%s AE %+d rejected (%s)%s", metering_names[app.metering],
                 value, film_status_name(status), app.live ? "" : "; camera unavailable");
        film_log(app.log, app.status, status, app.camera.last_result);
    } else update_status(control_names[app.control], status, app.camera.last_result);
}

static void update_status(const char *operation, FilmStatus status, uint32_t result)
{
    snprintf(app.status, sizeof app.status, "%s  %s", operation, film_status_name(status));
    film_log(app.log, operation, status, result);
}

static FilmStatus init(void *context, FilmPixelFormat format)
{
    FilmStatus status=film_camera_open(context,format,FILM_CAMERA_REAR1);
    if(status==FILM_OK)status=film_camera_request_15fps(context);
    if(status==FILM_OK)status=film_camera_select_exposure_mode(context,FILM_EXPOSURE_NATIVE_AE,0,film_ae_region_default(),app.log);
    if(status==FILM_OK)status=film_camera_prepare_raw(context,app.log);
    return status;
}

static FilmRawCaptureResult capture(void *context, FilmFrame *frame)
{
    film_log(app.log,"film-camera-command-raw/v1",FILM_OK,0);
    return film_camera_capture_raw(context,frame,app.log);
}

static uint64_t ticks(void *context)
{
    (void)context;
    return (uint64_t)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000.0));
}

static uint32_t device_result(void *context)
{
    return ((FilmCamera *)context)->last_result;
}

static void scan_looks(const char *directory)
{
    FilmLookCatalog catalog={0};FilmStatus status=film_lut_catalog_scan("film-lut-catalog/v1",directory,&catalog);
    film_log(app.log,"film-lut-catalog/v1",status,0);
    if(status==FILM_OK){free(app.luts);app.luts=catalog.looks;app.lut_count=catalog.count;}
    else update_status("LUT directory",status,0);
}

static unsigned find_look(const char *id)
{
    for (unsigned i = 0; i < app.lut_count; ++i)
        if (!strcmp(id, app.luts[i].key)) return i + 1;
    return 0;
}

static FilmStatus load_look_lut(const Look *look, FilmLut *lut)
{
    char path[768];
    snprintf(path, sizeof path, "%s%s", look->directory, look->name);
    unsigned line = 0;
    FilmStatus status = film_lut_load_path(path, lut, &line);
    if (status != FILM_OK && app.log) fprintf(app.log, "%s line %u\n", look->name, line);
    return status;
}

static void run_commands(void)
{
    FILE *commands = fopen(ROOT "commands.txt", "r");
    if (!commands) return;
    FILE *replies = fopen(ROOT "replies.txt", "w");
    if (replies) {
        FilmLut lut = {0};
        FilmDebug debug = {.ops = {.init=init, .capture_raw=capture, .microseconds=ticks, .device_result=device_result}, .context = &app.camera,
            .jpeg_path = ROOT "debug.jpg", .source_path = ROOT "debug.DNG", .ui = film_ui_new(3)};
        if (load_look_lut(&legacy_look, &lut) == FILM_OK) {
            debug.lut = &lut;
            memcpy(debug.ui.recipe.lut_id, "look.cube", sizeof "look.cube");
        }
        film_debug_serve(&debug, commands, replies);
        film_debug_clear(&debug);
        film_lut_free(&lut);
        fclose(replies);
    }
    fclose(commands);
    film_camera_close(&app.camera);
}

static unsigned swizzle(unsigned x, unsigned y, unsigned side)
{
    unsigned tile = (x >> 3) + (y >> 3) * (side / 8);
    unsigned offset = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) |
                      ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
    return tile * 64 + offset;
}

static uint8_t preview_channel(int fixed)
{
    int code = (fixed + 128) / 256;
    return code < 0 ? 0 : code > 255 ? 255 : code;
}

static void show_camera_image(const FilmImage *image, FilmYuv matrix, float saturation)
{
    app.roll_preview_id=0;
    static struct {
        int y[256], red[256], green_u[256], green_v[256], blue[256];
        FilmYuv matrix;
        float saturation;
        bool ready;
    } colors;
    if (!colors.ready || colors.matrix != matrix || colors.saturation != saturation) {
        FilmYuvTransform t = film_yuv_transform(matrix, saturation);
        for (int i = 0; i < 256; ++i) {
            const float scale = 255 * 256;
            colors.y[i] = lroundf((i - t.y_offset) * t.y_gain * scale);
            colors.red[i] = lroundf((i - 128) * t.r_cr * scale);
            colors.green_u[i] = lroundf((i - 128) * t.g_cb * scale);
            colors.green_v[i] = lroundf((i - 128) * t.g_cr * scale);
            colors.blue[i] = lroundf((i - 128) * t.b_cb * scale);
        }
        colors.matrix = matrix;
        colors.saturation = saturation;
        colors.ready = true;
    }
    C3D_FrameSync();
    uint8_t *tex = app.texture.data;
    for (unsigned y = 0; y < PREVIEW_TEX_ROWS; ++y) {
        const uint8_t *row = image->pixels + (y * image->height / PREVIEW_TEX_ROWS) * image->width * 2;
        for (unsigned x = 0; x < PREVIEW_TEX_SIDE; ++x) {
            unsigned sx = x * image->width / PREVIEW_TEX_SIDE;
            const uint8_t *pair = row + (sx & ~1u) * 2;
            int yy = colors.y[pair[(sx & 1) * 2]], u = pair[1], v = pair[3];
            unsigned i = swizzle(x, y, PREVIEW_TEX_SIDE) * 3;
            int b = yy + colors.blue[u], g = yy + colors.green_u[u] + colors.green_v[v];
            int r = yy + colors.red[v];
            const int white = 255 * 256;
            if (r < 0 || g < 0 || b < 0 || r > white || g > white || b > white) {
                FilmRgb fit = film_fit_chroma((FilmRgb){r / (float)white, g / (float)white, b / (float)white},
                                             yy / (float)white, 1);
                r = fit.r * white;
                g = fit.g * white;
                b = fit.b * white;
            }
            tex[i] = preview_channel(b);
            tex[i + 1] = preview_channel(g);
            tex[i + 2] = preview_channel(r);
        }
    }
    C3D_TexFlush(&app.texture);
    app.image_width = image->width;
    app.image_height = image->height;
}

static void show_image(const FilmImage *image, FilmYuv matrix)
{
    app.roll_preview_id=0;
    if(image->format==FILM_RAW10_RGGB) {
        FilmImage rgb={0};FilmStatus s=film_rgb24(image,matrix,&rgb);
        if(s==FILM_OK)show_image(&rgb,matrix);else update_status("RAW preview",s,0);
        film_image_free(&rgb);return;
    }
    if (image->format == FILM_YUYV) {
        show_camera_image(image, matrix, 0);
        return;
    }
    unsigned tex_w,tex_h;
    film_preview_texture_dims(image->width,image->height,&tex_w,&tex_h);
    C3D_FrameSync();
    uint8_t *tex = app.texture.data;
    for (unsigned y = 0; y < tex_h; ++y) {
        for (unsigned x = 0; x < tex_w; ++x) {
            FilmRgb c = film_decode_pixel(image, x * image->width / tex_w,
                                         y * image->height / tex_h, matrix);
            unsigned i = swizzle(x, y, PREVIEW_TEX_SIDE) * 3;
            tex[i] = (uint8_t)(c.b * 255 + 0.5f);
            tex[i + 1] = (uint8_t)(c.g * 255 + 0.5f);
            tex[i + 2] = (uint8_t)(c.r * 255 + 0.5f);
        }
    }
    C3D_TexFlush(&app.texture);
    app.image_width = image->width;
    app.image_height = image->height;
}

static void show_camera_closed(void)
{
    uint8_t black[3]={0};FilmImage image={1,1,FILM_RGB24,black};show_image(&image,FILM_601_FULL);
}

static void roll_path(char path[64], unsigned id)
{
    film_roll_original_path(path,64,ROLLS,id);
}

/* ROLL_PREVIEW_BEGIN */
static void roll_invalidate_thumbnails(void)
{
    for (unsigned i = 0; i < ROLL_VISIBLE_TEXTURES; ++i) app.thumbnails[i].id = 0;
}

static void roll_upload_thumbnail(RollThumbnail *thumb, size_t id, const FilmImage *image)
{
    thumb->id=id;thumb->ready=false;
    memset(thumb->texture.data,0,ROLL_TEX_SIDE*ROLL_TEX_SIDE*3);
    unsigned w = ROLL_TEX_SIDE, h = ROLL_TEX_ROWS;
    if (image->width*h > image->height*w) h = (image->height*w + image->width/2)/image->width;
    else w = (image->width*h + image->height/2)/image->height;
    if (!w) w = 1;
    if (!h) h = 1;
    unsigned left = (ROLL_TEX_SIDE-w)/2, top = (ROLL_TEX_ROWS-h)/2;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        const uint8_t *src=image->pixels+((size_t)(y*image->height/h)*image->width+x*image->width/w)*3;
        uint8_t *dst=(uint8_t *)thumb->texture.data+swizzle(left+x,top+y,ROLL_TEX_SIDE)*3;
        dst[0]=src[2];dst[1]=src[1];dst[2]=src[0];
    }
    C3D_TexFlush(&thumb->texture);thumb->ready=true;
}

static void roll_show_thumbnail(size_t index, size_t first, size_t id, const FilmImage *image)
{
    if (index < first || index - first >= ROLL_VISIBLE_TEXTURES) return;
    RollThumbnail *thumb = &app.thumbnails[index-first];
    if (thumb->allocated && thumb->id != id) roll_upload_thumbnail(thumb, id, image);
}

static FilmStatus roll_load_jpeg(size_t index, bool thumbnail, FilmImage *image)
{
    char path[96];
    snprintf(path, sizeof path, EXPORTS "%s", app.exports[index].name);
    return thumbnail ? film_roll_export_thumbnail(path, image) : film_roll_export_preview(path, image);
}

static bool roll_prepare_grid(void)
{
    if(app.ui.page!=FILM_ROLL)return false;
    size_t first = app.roll_jpg ? app.export_first : app.roll.first;
    size_t count = app.roll_jpg ? app.export_count : app.count;
    bool changed=false;
    for(unsigned slot=0;slot<ROLL_VISIBLE_TEXTURES;++slot){
        size_t index = first + slot;
        size_t id = index < count ? (app.roll_jpg ? index + 1 : app.photos[index]) : 0;
        RollThumbnail *thumb=&app.thumbnails[slot];if(thumb->id==id)continue;
        changed=true;thumb->id=id;thumb->ready=false;if(!id||!thumb->allocated)continue;
        FilmImage image={0};
        FilmStatus status = app.roll_jpg ? roll_load_jpeg(index, true, &image) :
            film_roll_jpeg_preview("film-roll-jpeg-preview/v1",PREVIEWS,(unsigned)id,NULL,&image);
        if(status==FILM_OK){
            C3D_FrameSync();
            roll_upload_thumbnail(thumb,id,&image);
        }
        film_image_free(&image);
        break; /* At most one visible thumbnail decode per UI iteration. */
    }
    return changed;
}
static void roll_show_selection(void)
{
    if (app.ui.page == FILM_ROLL && app.roll_jpg) return;
    if(!film_runtime_source_valid("film-roll-preview/v1")){update_status("Roll preview",FILM_STATE,0);return;}
    film_roll_sync(&app.roll,&app.ui);
    if(!app.count){app.image_width=app.image_height=app.roll_preview_id=0;app.roll_preview_format=0;app.roll_file_name[0]=0;return;}
    unsigned id=app.photos[app.ui.selection];
    if(app.decoded_id&&app.decoded_id!=id){film_raw_scene_free(&app.decoded_scene);app.decoded_id=app.darkroom_id=0;}
    if(app.roll_preview_id==id)return;
    char original[64] = {0};
    roll_path(original, id);
    const char *basename = strrchr(original, '/');
    snprintf(app.roll_file_name, sizeof app.roll_file_name, "%s", basename ? basename + 1 : original);
    FilmImage image={0};FilmRollPair pair={0};
    FilmStatus status=film_roll_jpeg_preview("film-roll-jpeg-preview/v1",PREVIEWS,id,&pair,&image);
    app.roll_preview_format=status==FILM_OK?pair.format:0;
    if(status==FILM_OK){
        show_image(&image,FILM_601_FULL);
        roll_show_thumbnail(app.ui.selection, app.roll.first, id, &image);
    }
    else{app.image_width=app.image_height=0;update_status("Not decoded; SELECT in Roll",status,0);}
    app.roll_preview_id=id;film_image_free(&image);
}

static int compare_export_names(const void *a, const void *b)
{
    const RollExport *first = a, *second = b;
    return strcmp(first->name, second->name);
}

static FilmStatus load_export_catalog(void)
{
    DIR *directory = opendir(EXPORTS);
    if (!directory) return FILM_IO;
    size_t count = 0, capacity = 0;
    RollExport *files = NULL;
    FilmStatus status = FILM_OK;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            if (errno) status = FILM_IO;
            break;
        }
        if (!film_roll_export_name_valid(entry->d_name)) continue;
        if (count == capacity) {
            if (capacity > SIZE_MAX / (2 * sizeof *files)) { status = FILM_NOMEM; break; }
            capacity = capacity ? capacity * 2 : 32;
            void *grown = realloc(files, capacity * sizeof *files);
            if (!grown) { status = FILM_NOMEM; break; }
            files = grown;
        }
        memcpy(files[count].name, entry->d_name, JPEG_NAME_BYTES);
        files[count++].marked = false;
    }
    if (closedir(directory) && status == FILM_OK) status = FILM_IO;
    if (status != FILM_OK) { free(files); return status; }
    if (count > 1) qsort(files, count, sizeof *files, compare_export_names);
    free(app.exports);
    app.exports = files;
    app.export_count = count;
    app.marked_export_count = 0;
    if (app.export_selection >= count) app.export_selection = count ? count - 1 : 0;
    if (app.pending_export_name[0]) {
        for (size_t i = 0; i < count; ++i) {
            if (strcmp(files[i].name, app.pending_export_name)) continue;
            app.export_selection = i;
            break;
        }
        app.pending_export_name[0] = 0;
    }
    return FILM_OK;
}

static void show_jpeg_selection(void)
{
    app.image_width = app.image_height = app.roll_preview_id = 0;
    app.export_first = film_roll_grid_first(app.export_first, app.export_selection, app.export_count);
    if (!app.export_count) return;
    FilmImage image = {0};
    FilmStatus status = roll_load_jpeg(app.export_selection, false, &image);
    if (status == FILM_OK) {
        show_image(&image, FILM_601_FULL);
        roll_show_thumbnail(app.export_selection, app.export_first, app.export_selection + 1, &image);
    } else update_status("JPEG preview failed", status, 0);
    film_image_free(&image);
}

static void refresh_jpeg_catalog(void)
{
    roll_invalidate_thumbnails();
    FilmStatus status = load_export_catalog();
    if (status == FILM_OK) show_jpeg_selection();
    else {
        app.image_width = app.image_height = app.export_count = 0;
        app.export_selection = app.export_first = 0;
        app.marked_export_count = 0;
        update_status("JPEG catalog", status, 0);
    }
}

static void select_roll_tab(bool jpg)
{
    if (app.roll_jpg == jpg) return;
    app.roll_jpg = jpg;
    app.roll_preview_id = 0;
    app.status[0] = 0;
    if (jpg) refresh_jpeg_catalog();
    else {
        roll_invalidate_thumbnails();
        roll_show_selection();
    }
}

static void select_jpeg(size_t index)
{
    if (index >= app.export_count || index == app.export_selection) return;
    app.export_selection = index;
    app.status[0] = 0;
    show_jpeg_selection();
}

static FilmRollDeleteInput roll_delete_buttons(u32 keys)
{
    return film_roll_delete_input(keys,KEY_A,KEY_X,
        KEY_A|KEY_B|KEY_X|KEY_Y|KEY_L|KEY_R|KEY_ZL|KEY_ZR|KEY_START|KEY_SELECT);
}

static void mark_jpeg(void)
{
    RollExport *item = &app.exports[app.export_selection];
    item->marked = !item->marked;
    if (item->marked) ++app.marked_export_count;
    else --app.marked_export_count;
}

static void jpeg_delete_input(u32 keys)
{
    FilmRollDeleteInput input = roll_delete_buttons(keys);
    if (input == ROLL_DELETE_WAIT) return;
    size_t requested = app.export_delete_count;
    app.export_delete_count = 0;
    if (input != ROLL_DELETE_CONFIRM) return;

    bool batch = app.marked_export_count != 0;
    size_t next = 0, removed = 0, next_selection = app.export_selection;
    for (size_t i = 0; i < app.export_count; ++i) {
        RollExport *item = &app.exports[i];
        bool target = batch ? item->marked : i == app.export_selection;
        if (target) {
            FilmStatus status = film_roll_delete_export(EXPORTS, item->name);
            if (status == FILM_OK) {
                ++removed;
                if (item->marked) --app.marked_export_count;
                if (i < app.export_selection) --next_selection;
                continue;
            }
            film_log(app.log, item->name, status, 0);
        }
        app.exports[next++] = *item;
    }
    app.export_count = next;
    app.export_selection = next ? (next_selection < next ? next_selection : next - 1) : 0;
    if (removed) roll_invalidate_thumbnails();
    show_jpeg_selection();
    if (removed == requested)
        snprintf(app.status, sizeof app.status, "Deleted %zu JPG", removed);
    else snprintf(app.status, sizeof app.status, "JPG deleted %zu, failed %zu", removed, requested - removed);
}

static void roll_delete_input(u32 keys)
{
    FilmRollDeleteInput input=roll_delete_buttons(keys);
    if(input==ROLL_DELETE_CANCEL){film_roll_cancel_delete(&app.roll);return;}
    if(input!=ROLL_DELETE_CONFIRM)return;
    unsigned id=app.roll.pending_id;
    FilmStatus status=app.save.thread?FILM_STATE:
        film_roll_confirm_delete(&app.roll,&app.ui,app.photos,&app.count,ROLLS,PREVIEWS);
    int delete_errno=status==FILM_IO?errno:0;
    if (status==FILM_OK) {
        app.roll_preview_id=0;app.roll_decode.decode_selection[id]=false;
        film_raw_scene_free(&app.decoded_scene);app.decoded_id=0;
        film_darkroom_discard(&app.room);app.darkroom_id=0;app.darkroom_ready=false;
        roll_show_selection();
        snprintf(app.status,sizeof app.status,"Original deleted; %u photos",app.count);
    } else {
        film_roll_cancel_delete(&app.roll);
        snprintf(app.status,sizeof app.status,"Delete #%04u %s errno=%d",id,film_status_name(status),delete_errno);
        film_log(app.log,app.status,status,delete_errno);
    }
}
/* ROLL_PREVIEW_END */

static void load_roll(void)
{
    bool exists[MAX_PHOTOS + 1] = {false};
    DIR *directory = opendir(ROLLS);
    if (directory) {
        struct dirent *entry;
        while ((entry = readdir(directory))) {
            unsigned id;
            char suffix;
            if (strlen(entry->d_name) == 12 && sscanf(entry->d_name, "ROLL%4u%*4s%c", &id, &suffix) == 1 &&
                id > 0 && id <= MAX_PHOTOS && (!strcmp(entry->d_name + 8, ".F3S")||!strcmp(entry->d_name + 8, ".DNG"))) exists[id] = true;
        }
        closedir(directory);
    }
    app.next_number = 1;
    for (unsigned i = 1; i <= MAX_PHOTOS; ++i) {
        if (exists[i]) {
            app.photos[app.count++] = i;
            app.next_number = i + 1;
        }
    }
    app.ui = film_ui_new(app.count);
    app.ui.looks = app.lut_count + 1;
    app.capture_strength = 1;
    if (app.lut_count) app.capture_look=&app.luts[0];
}

static void import_raw_on_device(void)
{
    if(app.save.thread)return;
    DIR *dir=opendir(RAWS);if(!dir){update_status("RAW folder",FILM_IO,0);return;}
    struct dirent *e;FilmStatus status=FILM_STATE;unsigned imported=0;
    while((e=readdir(dir))) {
        unsigned id;char tail;
        if(strlen(e->d_name)!=11||sscanf(e->d_name,"RAW%4u.BIN%c",&id,&tail)!=1||!id||id>MAX_PHOTOS||strcmp(e->d_name+7,".BIN"))continue;
        char output[64],input[96];roll_path(output,id);struct stat st;
        if(!stat(output,&st))continue;
        snprintf(input,sizeof input,RAWS "%s",e->d_name);
        status=film_raw_import("film-app-raw-import/v1",input,output);
        film_log(app.log,"film-app-raw-import/v1",status,0);
        if(status==FILM_OK)imported=id;
        break;
    }
    closedir(dir);
    if(imported){app.count=0;load_roll();app.ui.page=FILM_ROLL;app.darkroom_id=0;roll_show_selection();}
    update_status(imported?"RAW imported; SELECT decodes":"RAW import (RAWnnnn.BIN)",status,0);
}

static FilmStatus open_darkroom_original(unsigned id, FilmFrame *frame)
{
    FilmRollPair pair={0};
    FilmStatus status=film_roll_pair_index("film-roll-pair-index/v1",PREVIEWS,id,&pair);
    char name[64];roll_path(name,id);
    if(status==FILM_OK)status=film_frame_read(name,frame);
    if(status==FILM_OK)status=film_roll_pair_verify("film-roll-original-open/v1",frame,&pair);
    if(status!=FILM_OK)film_frame_free(frame);
    return status;
}

static FilmStatus open_selected_original(FilmFrame *frame)
{
    if (!app.count || app.ui.selection >= app.count) return FILM_STATE;
    return open_darkroom_original(app.photos[app.ui.selection], frame);
}

static FilmStatus develop_roll_preset(unsigned id, FilmRawScene *scene, unsigned *calibration);

static void prepare_selected_preview(void)
{
    if(app.save.thread||!app.count)return;
    if (app.preset_status[app.roll_preset] != FILM_OK) {
        update_status("Preset unavailable", app.preset_status[app.roll_preset], 0);
        return;
    }
    FilmStatus status=film_roll_decode_begin(&app.roll_decode,app.photos,app.count,app.ui.selection);
    if(status!=FILM_OK)update_status("Decode selection",status,0);
    else {
        film_darkroom_discard(&app.room);
        app.darkroom_id=0;
        app.darkroom_ready=false;
        app.batch_preset = app.presets[app.roll_preset];
        app.batch_develop = app.roll_preset && !film_darkroom_preset_is_default(&app.batch_preset);
    }
}

static void decode_roll_step(void)
{
    FilmRollDecode *batch=&app.roll_decode;
    unsigned id=batch->decode_ids[batch->decode_position];
    film_raw_scene_free(&app.decoded_scene);app.decoded_id=0;
    bool selected=id==app.photos[app.ui.selection];
    FilmRawScene temporary = {0};
    FilmRawScene *scene = selected ? &app.decoded_scene : &temporary;
    FilmStatus status=film_roll_decode("film-roll-decode/v1",ROLLS,PREVIEWS,id,
        selected || app.batch_develop ? scene : NULL,selected?&app.decoded_recipe:NULL);
    bool decoded = status == FILM_OK;
    if(decoded&&app.decoded_scene.pixels){app.decoded_id=id;app.decoded_calibration=0;}
    if (decoded && app.batch_develop) {
        unsigned calibration = 0;
        status = develop_roll_preset(id, scene, selected ? &app.decoded_calibration : &calibration);
    }
    film_raw_scene_free(&temporary);
    film_roll_decode_advance(batch,status==FILM_OK);
    app.darkroom_id=0;
    if(app.photos[app.ui.selection]==id)app.roll_preview_id=0;
    for(unsigned i=0;i<ROLL_VISIBLE_TEXTURES;++i)if(app.thumbnails[i].id==id)app.thumbnails[i].id=0;
    roll_show_selection();
    if (!decoded) {
        const char *stage=film_roll_decode_last_stage();
        int e=film_roll_decode_last_errno();
        if(app.log){
            fprintf(app.log,"ROLL #%04u decode failed stage=%s status=%s errno=%d; DNG unchanged\n",
                id,stage,film_status_name(status),e);
            fflush(app.log);
        }
        snprintf(app.status,sizeof app.status,"Decode %s: %s (errno %d)",
            stage,film_status_name(status),e);
    }
    else if (status != FILM_OK) update_status("Decoded; preset output failed",status,0);
    else if (!batch->decode_active && !app.batch_develop) update_status("Decoded; A: darkroom",FILM_OK,0);
}

static void apply_raw_curve_preset(unsigned selected)
{
    const FilmExposureCurve *curve=selected?&app.shot_matrix.shot:&app.shot_matrix.neutral;
    FilmDevelopOptions options={0};
    if(film_exposure_curve_apply(curve,&app.settings.recipe,&options)!=FILM_OK)return;
    app.settings.raw_shadows=options.raw_shadows;
    app.settings.raw_midtones=options.raw_midtones;
    app.settings.raw_highlights=options.raw_highlights;
    app.settings.raw_shoulder=options.raw_shoulder;
    app.settings.raw_local=0;
    app.settings.shot_curve_mode=selected;
}

static FilmStatus read_shot_reference(unsigned id, const FilmRawScene *scene, FilmExposureMatrix *out)
{
    FilmRollPair pair = {0};
    FilmStatus status = film_roll_pair_index("film-roll-pair-index/v1", PREVIEWS, id, &pair);
    if (status != FILM_OK || pair.format != FILM_RAW10_RGGB) return FILM_STATE;

    FilmExposureMatrix reference = {0};
    status = film_exposure_matrix_read("film-exposure-matrix-read/v1", PREVIEWS,
        id, pair.source_crc, &reference);
    if (status == FILM_OK && !reference.fitted) {
        FilmStatus gray = film_gray_pair_verify("film-gray-pair-verify/v1", PREVIEWS,
                                               id, pair.source_crc);
        if (gray != FILM_IO) return FILM_STATE;
        status = film_exposure_matrix_fit("film-exposure-matrix-fit/v1", &reference, scene);
    }
    if (status == FILM_OK) *out = reference;
    return status;
}

static void sync_darkroom(void)
{
    if (app.ui.page != FILM_DARKROOM) return;
    if(!app.count){film_darkroom_discard(&app.room);app.darkroom_id=0;app.darkroom_ready=false;app.source_width=app.source_height=0;return;}
    unsigned id = app.count ? app.photos[app.ui.selection] : MAX_PHOTOS + app.ui.selection + 1;
    if (id == app.darkroom_id) return;
    FilmFrame frame = {.recipe = film_default_recipe()};
    FilmStatus status = FILM_OK;
    if(app.decoded_id==id&&app.decoded_scene.pixels){
        frame.recipe=app.decoded_recipe;app.roll_preview_format=FILM_RAW10_RGGB;
        frame.source.width=app.decoded_scene.width;frame.source.height=app.decoded_scene.height;
    }else if (app.count) {
        film_raw_scene_free(&app.decoded_scene);app.decoded_id=0;
        FilmRollPair pair={0};
        status=film_roll_pair_index("film-roll-pair-index/v1",PREVIEWS,id,&pair);
        if(status==FILM_OK)app.roll_preview_format=pair.format;
        if(status==FILM_OK&&pair.format==FILM_RAW10_RGGB){
            status=film_roll_decode_load("film-roll-decode-load/v1",ROLLS,PREVIEWS,id,&app.decoded_scene);
            if(status==FILM_OK){
                char name[64];roll_path(name,id);
                /* Standard DNG has no private recipe. Legacy F3S retains it. */
                if(!strcasecmp(name+strlen(name)-4,".F3S"))status=open_selected_original(&frame);
                else frame.recipe=film_default_recipe();
                if(status==FILM_OK){app.decoded_id=id;app.decoded_calibration=0;app.decoded_recipe=frame.recipe;frame.source.width=pair.width;frame.source.height=pair.height;}
            }
        }else if(status==FILM_OK)status=open_selected_original(&frame);
    } else {
        frame.recipe = app.ui.recipe;
        frame.recipe.grain_amount = .3f;
        frame.recipe.grain_seed += app.ui.selection;
        if (app.capture_look) {
            frame.recipe.profile=film_default_recipe().profile;
            if (status == FILM_OK) {
                strcpy(frame.recipe.lut_id, app.capture_look->key);
                frame.recipe.profile.strength = app.capture_strength;
            }
        }
    }
    film_darkroom_discard(&app.room);
    app.source_width = frame.source.width ? frame.source.width : 640;
    app.source_height = frame.source.height ? frame.source.height : 480;
    app.darkroom_id = id;
    app.darkroom_ready = status == FILM_OK;
    if (app.darkroom_preset) app.settings = app.presets[0];
    app.settings.recipe = app.saved_recipe = frame.recipe;
    app.shot_matrix=film_exposure_matrix_default();
    app.settings.shot_curve_mode=0;
    if (status == FILM_OK && app.roll_preview_format == FILM_RAW10_RGGB) {
        apply_raw_curve_preset(0);
        app.saved_recipe = app.settings.recipe;
    }
    app.saved_aspect = frame.recipe.aspect;
    app.presets[0] = app.settings;
    if (app.darkroom_preset) app.settings = app.presets[app.darkroom_preset];
    app.ui.look = find_look(app.settings.recipe.lut_id);
    if (status != FILM_OK){
        film_raw_scene_free(&app.decoded_scene);app.decoded_id=0;
        update_status("Roll SELECT: decode first", status, 0);
    }
    film_frame_free(&frame);
}

static unsigned raw_scene_key(const FilmDarkroomPreset *preset)
{
    return preset->raw_calibration | ((unsigned)lroundf(100* preset->chroma_denoise)<<8);
}

static void change_darkroom_look(int direction)
{
    unsigned index = (app.ui.look + app.ui.looks + direction) % app.ui.looks;
    const Look *look = index ? &app.luts[index - 1] : NULL;
    const char *id = look ? look->key : "";
    if (!strcmp(id, app.settings.recipe.lut_id)) return;
    FilmProfile preset = film_default_recipe().profile;
    film_ui_select_look(&app.settings.recipe, &app.saved_recipe, id, &preset);
    app.ui.look = index;

}

static void select_darkroom_preset(unsigned tab)
{
    if (tab >= PRESET_COUNT || tab == app.darkroom_preset) return;
    if (!app.darkroom_preset) app.presets[0] = app.settings;
    app.darkroom_preset = tab;
    app.settings = app.presets[tab];
    app.ui.look = find_look(app.settings.recipe.lut_id);
    film_darkroom_discard(&app.room);
    roll_show_selection();
    if (app.preset_status[tab] == FILM_OK)
        snprintf(app.status, sizeof app.status, "Preset %u", tab + 1);
    else update_status("Preset load failed", app.preset_status[tab], 0);
}

static void confirm_darkroom_preset(bool accept)
{
    app.preset_confirm = false;
    if (!accept) {
        snprintf(app.status, sizeof app.status, "Preset save canceled");
        return;
    }
    unsigned tab = app.darkroom_preset;
    if (!tab || tab >= PRESET_COUNT) return;
    FilmDarkroomPreset preset = app.settings;
    film_darkroom_preset_normalize(&preset);
    if(preset.recipe.grain_amount>0 && preset.recipe.grain_seed==film_default_recipe().grain_seed){
        uint64_t entropy=svcGetSystemTick() ^ (osGetTime()<<17);
        preset.recipe.grain_seed=film_grain_seed((uint32_t)entropy,(uint32_t)(entropy>>32),tab);
    }
    FilmPresetWriteDetail detail;
    FilmStatus status = film_darkroom_preset_write(preset_paths[tab], &preset, &detail);
    if (status == FILM_OK) {
        film_bake_scene_curve(&app.curves[tab],preset.raw_shadows,preset.raw_midtones,preset.raw_highlights);
        if(app.settings.recipe.grain_seed!=preset.recipe.grain_seed)film_darkroom_discard(&app.room);
        app.settings.recipe.grain_seed=preset.recipe.grain_seed;
        app.presets[tab] = preset;
        app.preset_status[tab] = FILM_OK;
        snprintf(app.status, sizeof app.status, "Preset %u saved", tab + 1);
    } else {
        if (detail.preset_fs_result)
            snprintf(app.status, sizeof app.status, "Preset %u %s: %s (FS %08" PRIX32 ")",
                     tab + 1, detail.preset_write_stage, film_status_name(status), detail.preset_fs_result);
        else if (detail.system_error)
            snprintf(app.status, sizeof app.status, "Preset %u %s: %s (errno %d)",
                     tab + 1, detail.preset_write_stage, film_status_name(status), detail.system_error);
        else snprintf(app.status, sizeof app.status, "Preset %u %s: %s",
                      tab + 1, detail.preset_write_stage, film_status_name(status));
        film_log(app.log, app.status, status, detail.preset_fs_result);
    }
}

static void adjust_darkroom(int direction)
{
    if (app.room.row == DARKROOM_SAVE_PRESET) {
        if (direction > 0 && app.darkroom_preset) app.preset_confirm = true;
        return;
    }
    if (app.room.row==DARKROOM_WB_SHIFT) {
        app.room.pending_wb=app.settings.recipe.white_balance;
        app.room.wb_editor=true;
        return;
    }
    bool curve_edit = (!app.darkroom_ready || app.roll_preview_format==FILM_RAW10_RGGB) &&
       (app.room.row==DARKROOM_EXPOSURE||app.room.row==DARKROOM_RAW_SHADOWS||
        app.room.row==DARKROOM_RAW_MIDTONES||app.room.row==DARKROOM_RAW_HIGHLIGHTS||
        app.room.row==DARKROOM_RAW_SHOULDER||app.room.row==DARKROOM_RAW_LOCAL);
    if (curve_edit && app.darkroom_ready && app.settings.shot_curve_mode == 1) {
        if (app.decoded_id != app.darkroom_id ||
            !app.shot_matrix.fitted ||
            app.decoded_calibration != raw_scene_key(&app.settings)) {
            snprintf(app.status, sizeof app.status, "Press A to load Shot before editing");
            return;
        }
        apply_raw_curve_preset(1);
    }
    bool geometry=film_darkroom_geometry_row(app.room.row);
    if (!geometry) film_darkroom_discard(&app.room);
    if (app.room.row==DARKROOM_COMPOSITION) {
        unsigned width = app.source_width ? app.source_width : FILM_AE_VGA_WIDTH;
        unsigned height = app.source_height ? app.source_height : FILM_AE_VGA_HEIGHT;
        film_composition_percent(&app.settings.recipe,width,height,direction);
    }
    else if (app.room.row == DARKROOM_LOOK) change_darkroom_look(direction);
    else if (app.room.row == DARKROOM_GRAIN_KIND)
        app.settings.grain = (app.settings.grain + FILM_GRAIN_COUNT + direction) % FILM_GRAIN_COUNT;
    else if(app.room.row==DARKROOM_GRAIN_BACKEND)app.settings.grain_gpu=!app.settings.grain_gpu;
    else if(app.room.row==DARKROOM_GRAIN_SIZE)app.settings.grain_size=fminf(4,fmaxf(.25f,app.settings.grain_size+direction*.25f));
    else if(app.room.row==DARKROOM_GRAIN_SHADOW)app.settings.grain_shadow=fminf(2,fmaxf(0,app.settings.grain_shadow+direction*.1f));
    else if(app.room.row==DARKROOM_GRAIN_MID)app.settings.grain_mid=fminf(2,fmaxf(0,app.settings.grain_mid+direction*.1f));
    else if(app.room.row==DARKROOM_GRAIN_HIGH)app.settings.grain_highlight=fminf(2,fmaxf(0,app.settings.grain_highlight+direction*.1f));
    else if(app.room.row==DARKROOM_RAW_CALIBRATION){
        static const unsigned profiles[]={0,FILM_CCM_TRIAL,FILM_REGISTER_WB,FILM_AUTO_BALANCE};
        for(int i=0;i<4;i++)if(profiles[i]==app.settings.raw_calibration){
            app.settings.raw_calibration=profiles[(i+direction+4)%4];break;
        }
    }
    else if(app.room.row==DARKROOM_RAW_CURVE){
        if(!app.darkroom_ready || app.roll_preview_format==FILM_RAW10_RGGB){
            unsigned mode=app.settings.shot_curve_mode;
            unsigned target=mode==2?(direction>0?1u:0u):
                mode==0?(direction>0?1u:3u):mode==1?(direction>0?3u:0u):(direction>0?0u:1u);
            if (target) {
                app.settings.shot_curve_mode = target;
                snprintf(app.status, sizeof app.status, "%s selected; A: preview",target==3?"Meter":"Shot");
            } else apply_raw_curve_preset(0);
        }
    }
    else if(app.room.row==DARKROOM_RAW_SHADOWS)app.settings.raw_shadows=fminf(2.5f,fmaxf(-2.5f,app.settings.raw_shadows+.5f*direction));
    else if(app.room.row==DARKROOM_RAW_MIDTONES)app.settings.raw_midtones=fminf(2.5f,fmaxf(-2.5f,app.settings.raw_midtones+.5f*direction));
    else if(app.room.row==DARKROOM_RAW_HIGHLIGHTS)app.settings.raw_highlights=fminf(2.5f,fmaxf(-2.5f,app.settings.raw_highlights+.5f*direction));
    else if(app.room.row==DARKROOM_RAW_SHOULDER)app.settings.raw_shoulder=fminf(.95f,fmaxf(0,roundf(app.settings.raw_shoulder*20+direction)/20));
    else if(app.room.row==DARKROOM_RAW_LOCAL)app.settings.raw_local=fminf(1,fmaxf(0,app.settings.raw_local+.1f*direction));
    else if(app.room.row==DARKROOM_DENOISE)app.settings.chroma_denoise=fminf(1,fmaxf(0,app.settings.chroma_denoise+direction*.1f));
    else if (app.room.row == DARKROOM_HALATION) app.settings.halation = !app.settings.halation;
    else film_darkroom_adjust(&app.settings.recipe, app.room.row, direction);
    if (curve_edit) {
        if(app.settings.shot_curve_mode!=3)app.settings.shot_curve_mode=2;
    } /* Edits are independent of saved presets. */
    if (geometry) film_darkroom_update_geometry(&app.room,&app.settings.recipe);
}

static FilmStatus update_preview(void)
{
    FilmRawPreparationState before = app.camera.raw_preparation.state;
    FilmImage image = {0};
    FilmStatus status = film_camera_preview_start(&app.camera);
    if (status == FILM_OK) status = film_camera_preview_poll(&app.camera, &image);
    if (status != FILM_OK) {
        film_log(app.log, "film-camera-native-preview/v1", status, app.camera.last_result);
        reset_preview_tracking();
    }
    const FilmRawPreparation *prepared = &app.camera.raw_preparation;
    if (before != prepared->state) {
        if (prepared->state == FILM_RAW_RETRYABLE)
            snprintf(app.status, sizeof app.status, "RAW prep read failed; SELECT+L retries");
        else if (prepared->state == FILM_RAW_UNSUPPORTED)
            snprintf(app.status, sizeof app.status, "RAW camera profile unsupported");
        else if (prepared->state == FILM_RAW_LOST)
            update_status("RAW preparation state invalid", prepared->status, app.camera.last_result);
        /* The camera header shows readiness. Keep the last shutter result
         * visible while its following preview settles. */
    }
    if (status == FILM_OK && image.pixels) {
        FilmExposureMode mode=(FilmExposureMode)app.camera_values[FILM_CAM_EXPOSURE_MODE];
        FilmMeterReading reading=film_camera_sample_preview(&app.stability,&image,app.camera_yuv,app.ui.recipe.aspect,FILM_METER_MANUAL);
        app.preview_highlights=reading.highlights;
        app.last_native_frame_ms=osGetTime();
        show_camera_image(&image, app.camera_yuv, 0);
        if (mode == FILM_EXPOSURE_MANUAL && app.camera.exposure.ready) {
            if (app.camera.exposure.step != app.camera_values[FILM_CAM_EXPOSURE]) {
                FilmStatus exposure = apply_exposure(app.camera_values[FILM_CAM_EXPOSURE]);
                if (exposure != FILM_OK) update_status("Manual exposure", exposure, app.camera.last_result);
                if (!app.camera.initialized) return exposure;
            } else {
                app.applied_exposure = app.camera.exposure.step;
                app.manual_applied = true;
            }
        }
        uint64_t now = osGetTime();
        if (!app.preview_period) app.preview_period = now;
        else if (now - app.preview_period >= 1000) {
            ++app.preview_frames;
            app.preview_fps = (app.preview_frames * UINT64_C(1000)) / (now - app.preview_period);
            app.preview_period = now;
            app.preview_frames = 0;
        } else ++app.preview_frames;

    }
    return status;
}

static uint64_t shutter_ticks(void)
{
    return svcGetSystemTick();
}

static int64_t shutter_elapsed_us(uint64_t start, uint64_t end)
{
    return end && end >= start ? (int64_t)((end - start) * UINT64_C(1000000) / SYSCLOCK_ARM11) : -1;
}

static void save_capture(void *argument)
{
    CaptureSave *save = argument;
    atomic_store(&app.camera.capture_phase,FILM_CAPTURE_VERIFY);
    if(app.log&&atomic_load(&app.camera.debug_mode)){fprintf(app.log,"RAW acquisition begin mode=%u expected_step=%d\n",app.camera.exposure_mode,save->expected_step);fflush(app.log);}
    if (app.camera.exposure_mode == FILM_EXPOSURE_MANUAL && app.camera.exposure.step != save->expected_step)
        save->acquisition.capture_status = FILM_STATE;
    else save->acquisition = film_camera_capture_raw(&app.camera, &save->frame, app.log);
    if (!save->acquisition.raw_valid) {
        atomic_store(&app.camera.shutter_phase, FILM_SHUTTER_DONE);
        return;
    }
    atomic_store(&app.camera.shutter_phase, FILM_SHUTTER_SAVING);
    char path[64];
    snprintf(path, sizeof path, ROLLS "ROLL%04u.DNG", save->id);
    FilmStatus saved = film_roll_capture_save_timed("film-roll-capture-save/v1", &save->frame,
                                           path, PREVIEWS, save->id, &save->result, shutter_ticks);
    if (saved == FILM_OK && save->acquisition.camera_outcome != FILM_RAW_CAMERA_LOST) {
        if (save->shutter_intent == FILM_SHUTTER_SHOT_REFERENCE || save->shutter_intent==FILM_SHUTTER_DR) {
            save->matrix.id = save->id;
            save->matrix.source_crc = film_roll_frame_crc(&save->frame);
            save->reference_status = film_exposure_matrix_write("film-exposure-matrix-write/v1",
                PREVIEWS, &save->matrix);
            film_log(app.log, "Shot reference", save->reference_status, save->id);
        } else if (save->shutter_intent == FILM_SHUTTER_GRAY_PAIR) {
            save->gray_pair.id = save->id;
            save->gray_pair.raw_source_crc = film_roll_frame_crc(&save->frame);
            save->reference_status = film_gray_pair_write("film-gray-pair-write/v1", PREVIEWS, &save->gray_pair);
            if (save->reference_status == FILM_OK)
                save->reference_status = film_gray_pair_verify("film-gray-pair-verify/v1", PREVIEWS,
                    save->id, save->gray_pair.raw_source_crc);
            film_log(app.log, "Gray preview YUV / DNG paired evidence", save->reference_status, save->id);
        }
    }
    atomic_store(&app.camera.shutter_phase, FILM_SHUTTER_DONE);
}

static bool finish_capture(bool wait)
{
    CaptureSave *save = &app.save;
    if (!save->thread) return false;
    u64 timeout = wait ? U64_MAX : 0;
    Result joined = save->completion == UINT32_MAX ? threadJoin(save->thread, timeout) :
                                                   svcWaitSynchronization(save->completion, timeout);
    if (joined != 0) return false;
    threadFree(save->thread);
    atomic_store(&app.camera.shutter_phase, FILM_SHUTTER_IDLE);

    app.live = app.camera.initialized;
    app.preview_failed = !app.live;
    reset_preview_tracking();
    bool saved = save->result.written;
    if (saved) {
        ++app.next_number;
        if (!app.count) app.ui.photos = 0;
        app.photos[app.count++] = save->id;
        film_ui_add_photo(&app.ui);
    }

    const FilmRawCaptureResult *raw = &save->acquisition;
    const char *photo = !raw->raw_valid ? "RAW failed" :
        !saved ? "DNG write failed" : save->result.verification_status != FILM_OK ? "DNG kept; verify failed" :
        save->reference_status != FILM_OK ? "DNG verified; reference failed" :
        raw->camera_outcome != FILM_RAW_CAMERA_LOST && save->shutter_intent == FILM_SHUTTER_GRAY_PAIR ? "DNG + F3Y saved" :
        raw->camera_outcome != FILM_RAW_CAMERA_LOST && save->shutter_intent == FILM_SHUTTER_SHOT_REFERENCE ? "DNG + F3E saved" :
        raw->camera_outcome != FILM_RAW_CAMERA_LOST && save->shutter_intent==FILM_SHUTTER_DR ? "DR saved / use Shot" :
        "DNG verified";
    const char *camera = raw->camera_outcome == FILM_RAW_CAMERA_LOST ? "CAM unavailable; L reopens" :
        raw->camera_outcome == FILM_RAW_CAMERA_RESTORED ? "CAM restored" : "CAM unchanged";
    snprintf(app.status, sizeof app.status, "%s | %s", photo, camera);
    if (app.log) fprintf(app.log, "%s #%04u raw_valid=%u capture=%s camera=%u restore=%s "
        "written=%u write=%s verify=%s\n",
        save->capture_mode, save->id, raw->raw_valid, film_status_name(raw->capture_status),
        raw->camera_outcome, film_status_name(raw->restore_status),
        saved, raw->raw_valid ? film_status_name(save->result.write_status) : "not_attempted",
        saved ? film_status_name(save->result.verification_status) : "not_attempted");
    if (app.log) {
        uint64_t start = save->shutter_tick;
        fprintf(app.log, "SHUTTER_TIMING id=%04u sensor=REAR1 fps=15 mode=%u zoom=%u "
            "arm_us=%" PRId64 " raw_valid_us=%" PRId64 " camera_done_us=%" PRId64
            " write_done_us=%" PRId64 " verify_done_us=%" PRId64 " camera=%u\n",
            save->id, save->timed_exposure_mode, save->timed_zoom,
            shutter_elapsed_us(start, raw->raw_arm_tick), shutter_elapsed_us(start, raw->raw_valid_tick),
            shutter_elapsed_us(start, raw->camera_done_tick),
            shutter_elapsed_us(start, save->result.write_finished_tick),
            shutter_elapsed_us(start, save->result.verify_finished_tick), raw->camera_outcome);
        fflush(app.log);
    }
    film_frame_free(&save->frame);
    free(save->gray_pair.preview.pixels);
    *save = (CaptureSave){0};
    return saved;
}

static bool capture_photo(FilmShutterIntent intent, uint64_t shutter_tick)
{
    CaptureSave *save = &app.save;
    if (save->thread) return false;
    if(intent==FILM_SHUTTER_DNG&&app.dr_mode&&app.camera.exposure_mode==FILM_EXPOSURE_NATIVE_AE)
        intent=FILM_SHUTTER_DR;
    const char *source = intent==FILM_SHUTTER_DR?"film-camera-shutter-dr/v1":
                         intent == FILM_SHUTTER_SHOT_REFERENCE ? "film-camera-shutter-shot-reference/v1" :
                         intent == FILM_SHUTTER_GRAY_PAIR ? "film-gray-pair-write/v1" : "film-camera-shutter-raw/v1";
    if (!film_runtime_source_valid(source)) return false;
    FilmShutterReadiness ready = film_camera_raw_shutter_readiness("film-camera-shutter-raw/v1", &app.camera);
    if (ready == FILM_SHUTTER_READY && app.camera.exposure_mode == FILM_EXPOSURE_MANUAL &&
        app.camera.exposure.step != app.camera_values[FILM_CAM_EXPOSURE]) ready = FILM_SHUTTER_SETTLING;
    if (ready != FILM_SHUTTER_READY) {
        const char *message;
        switch (ready) {
        case FILM_SHUTTER_CAMERA_OFF: message = app.preview_failed ? "Camera failed; L reopens" : "L opens the camera"; break;
        case FILM_SHUTTER_UNSUPPORTED: message = "Lens cannot capture RAW"; break;
        case FILM_SHUTTER_SETTLING: message = "Manual gain settling"; break;
        case FILM_SHUTTER_PREPARING: message = "Waiting for RAW preview"; break;
        case FILM_SHUTTER_RETRYABLE: message = "RAW prep read failed; SELECT+L retries"; break;
        case FILM_SHUTTER_FAILED: message = app.camera.exposure.failed ? "Manual gain lock failed" : "RAW preparation failed"; break;
        default: message = "Invalid shutter state"; break;
        }
        snprintf(app.status, sizeof app.status, "%s", message);
        return false;
    }
    if (app.next_number > MAX_PHOTOS) { update_status("Capture", FILM_STATE, 0); return false; }
    if (intent != FILM_SHUTTER_DNG) {
        uint64_t now = osGetTime();
        if (app.camera.exposure_mode != FILM_EXPOSURE_NATIVE_AE || (intent!=FILM_SHUTTER_DR&&app.camera.zoom != 1) ||
            app.camera.format != FILM_YUYV || !app.camera.preview_ready ||
            !app.last_native_frame_ms || now < app.last_native_frame_ms ||
            now - app.last_native_frame_ms > 2500 || !app.stability.preview_valid ||
            !app.camera.ae_window_applied) {
            snprintf(app.status, sizeof app.status, "Reference needs fresh Native AE 1x preview");
            return false;
        }
        if (intent == FILM_SHUTTER_SHOT_REFERENCE && !film_ae_region_is_full(app.camera.ae_window)) {
            snprintf(app.status, sizeof app.status, "Shot reference needs Global metering");
            return false;
        }
    }
    film_raw_scene_free(&app.decoded_scene);
    app.decoded_id = app.darkroom_id = 0;
    save->acquisition.capture_status = FILM_STATE;
    save->shutter_tick = shutter_tick;
    save->timed_exposure_mode = app.camera.exposure_mode;
    save->timed_zoom = app.camera.zoom;
    save->expected_step = app.camera_values[FILM_CAM_EXPOSURE];
    save->id = app.next_number;
    save->shutter_intent = intent;
    save->capture_mode = "DNG";
    save->frame.recipe = film_ui_capture_recipe(&app.ui);
    if (intent == FILM_SHUTTER_SHOT_REFERENCE||intent==FILM_SHUTTER_DR) {
        save->capture_mode = "DNG + F3E";
        save->matrix = film_exposure_matrix_default();
        save->matrix.exposure_mode = FILM_EXPOSURE_NATIVE_AE;
        save->matrix.native_level = app.camera.native_ae_level;
        save->matrix.preview_valid = true;
        if(intent==FILM_SHUTTER_DR){
            save->matrix.shot=film_dr_curve(app.camera_values[FILM_CAM_EV_COMP],app.camera.native_ae_level);
            save->matrix.fitted=true; /* precomputed curve, no later chart fit */
        }
        memcpy(save->matrix.preview_linear, app.stability.preview_linear, sizeof save->matrix.preview_linear);
    } else if (intent == FILM_SHUTTER_GRAY_PAIR) {
        /* The previous slot completed before the current receive was armed.
         * Copy it before handing ownership over to the shutter worker. */
        if (!app.camera.preview_dma[app.camera.preview_pending ^ 1]) {
            update_status("Gray pair: preview buffer unavailable", FILM_STATE, 0);
            *save = (CaptureSave){0};
            return false;
        }
        FilmCameraAutoState state=film_camera_auto_state(&app.camera);
        if (R_FAILED((Result)state.exposure_result) || R_FAILED((Result)state.white_balance_result) || !state.exposure) {
            update_status("Gray pair: AE readback failed",FILM_STATE,state.exposure_result);
            *save=(CaptureSave){0};return false;
        }
        uint8_t *pixels=malloc(640u*480u*2u);
        if(!pixels){update_status("Gray pair: memory",FILM_NOMEM,0);*save=(CaptureSave){0};return false;}
        memcpy(pixels,app.camera.preview_dma[app.camera.preview_pending^1],640u*480u*2u);
        save->capture_mode = "DNG + F3Y";
        save->gray_pair=(FilmGrayPair){
            .preview={640,480,FILM_YUYV,pixels},.yuv=app.camera_yuv,
            .meter_region=app.camera.ae_window,
            .preview_time_ms=app.last_native_frame_ms,
            .native_level=app.camera.native_ae_level,
            .exposure_mode=FILM_EXPOSURE_NATIVE_AE,
            .native_ae=state.exposure,.native_awb=state.white_balance};
    }
    atomic_store(&app.camera.capture_phase, FILM_CAPTURE_VERIFY);
    atomic_store(&app.camera.shutter_phase, FILM_SHUTTER_ACQUIRING);
    snprintf(app.status,sizeof app.status,"Capturing RAW #%04u",save->id);
    s32 priority=0x30;svcGetThreadPriority(&priority,CUR_THREAD_HANDLE);
    save->thread=threadCreate(save_capture,save,16*1024,priority<0x3f?priority+1:priority,0,false);
    if(save->thread){save->completion=threadGetHandle(save->thread);return true;}
    atomic_store(&app.camera.shutter_phase, FILM_SHUTTER_IDLE);
    update_status("RAW worker allocation",FILM_NOMEM,0);
    free(save->gray_pair.preview.pixels);*save=(CaptureSave){0};return false;
}

static void draw(C3D_RenderTarget *top,C3D_RenderTarget *bottom);
static void serve_selected_evidence(C3D_RenderTarget *top,C3D_RenderTarget *bottom)
{
    if(!film_runtime_source_valid("film-app-frozen-evidence/v1"))return;
    finish_capture(true);
    if(!app.count){update_status("No saved photo",FILM_STATE,0);return;}
    film_camera_close(&app.camera);app.live=false;reset_preview_tracking();
    if(app.log)fflush(app.log);
    unsigned id=app.photos[app.ui.selection];char original[64],jpeg[80],index[80],run[80];
    roll_path(original,id);snprintf(jpeg,sizeof jpeg,PREVIEWS "ROLL%04u.JPG",id);
    snprintf(index,sizeof index,PREVIEWS "ROLL%04u.F3I",id);
    snprintf(run,sizeof run,"film-app-%04u-%llu",id,(unsigned long long)osGetTime());
    const char *paths[4]={original,jpeg,index,LOGS "film3ds.log"};
    app.probe_title="Existing online recovery";memset(app.probe_rows,0,sizeof app.probe_rows);
    snprintf(app.probe_rows[0],sizeof app.probe_rows[0],"Photo #%04u; FILMRAM HTTP port 5000",id);
    snprintf(app.probe_rows[1],sizeof app.probe_rows[1],"Keep open; START returns to app");draw(top,bottom);
    bool served=film_app_evidence_serve(run,paths);
    app.probe_title=NULL;update_status(served?"Recovery ended; L: reopen camera":"Recovery snapshot failed",served?FILM_OK:FILM_IO,0);
}

static FilmStatus cost_cpu_output(const char *source,const FilmDevelopCanvas *canvas,
    const FilmRecipe *recipe,const FilmDevelopOptions *options,FilmImage *out)
{
    if(!source || strcmp(source,"film-darkroom-gpu-output/v1") || !film_runtime_source_valid(source) ||
       !film_runtime_source_valid("film-darkroom-gpu-cost/v1") || !options || !options->output_timing)return FILM_STATE;
    FilmDevelopOptions cpu=*options;
    cpu.output_renderer=NULL;
    cpu.output_timing=NULL;
    uint64_t start=shutter_ticks();
    FilmStatus s=film_develop_canvas_render(canvas,recipe,&cpu,false,out);
#ifdef FILM_AE_PROBE
    unsigned method=options->output_timing->lab_method;
    if(s==FILM_OK && (method==FILM_LAB_TEV || method==FILM_LAB_OVERLAY)){
        const unsigned coeff[]={192,224,160};
        for(size_t i=0;i<(size_t)out->width*out->height*3;i++)
            out->pixels[i]=(out->pixels[i]*coeff[i%3]+127)/255;
    }
#endif
    options->output_timing->output_ticks=shutter_ticks()-start;
    return s;
}

static FilmStatus render_darkroom(FilmDarkroom *room, unsigned id, FilmPixelFormat format,
                                  FilmRawScene *scene, unsigned *calibration,
                                  FilmDarkroomPreset settings, bool output_only, FilmGpuOutputTiming *bench_timing)
{
    bool interactive = room == &app.room;
    bool timed = !bench_timing && app.debug.debug_mode && app.log;
    uint64_t started = timed ? shutter_ticks() : 0;
    FilmGpuOutputTiming gpu = {0};
    FilmFrame frame = {0};
    FilmRawScene half = {0};
    const FilmLut *lut = NULL;
    FilmCameraColor camera_color;
    FilmRawIsp raw_isp;
    FilmDevelopOptions options = {.adaptive_grain=true, .grain=settings.grain, .halation=settings.halation,
        .curve_cache=&app.curves[interactive?app.darkroom_preset:app.roll_preset],
        .raw_shadows=settings.raw_shadows, .raw_midtones=settings.raw_midtones,
        .raw_highlights=settings.raw_highlights, .raw_shoulder=settings.raw_shoulder,
        .raw_local=settings.raw_local, .raw_local_limit=1.5f,
        .layered_grain=true, .chroma_denoise=settings.chroma_denoise, .grain_size=settings.grain_size,
        .grain_shadow=settings.grain_shadow, .grain_mid=settings.grain_mid, .grain_highlight=settings.grain_highlight,
        .output_renderer=settings.grain_gpu?film_3ds_canvas_output:NULL,
        .output_timing=timed && settings.grain_gpu?&gpu:NULL,
        .grain_renderer=settings.grain_gpu?film_3ds_grain_layered:film_grain_layered_texture,
        .grain_texture=settings.grain==FILM_GRAIN_MEDIUM&&app.grain_texture.pixels?&app.grain_texture:NULL};
    if (bench_timing) {
        options.output_timing=bench_timing;
        if (!settings.grain_gpu) options.output_renderer=cost_cpu_output;
#ifdef FILM_AE_PROBE
        else if(bench_timing->lab_method) options.output_renderer=film_3ds_lab_output;
#endif
    }
    bool raw = format == FILM_RAW10_RGGB;
    bool use_half = raw && !output_only && bench_timing;
    FilmStatus status = FILM_OK;
    if (raw) {
        if (!scene || !scene->pixels || !calibration) return FILM_STATE;
        if (!film_darkroom_isp_valid(settings.raw_calibration)) return FILM_INVALID;
        unsigned isp_key = raw_scene_key(&settings);
        options.chroma_denoise=0;
        if (*calibration != isp_key) {
            status = open_darkroom_original(id, &frame);
            if (status == FILM_OK && settings.raw_calibration == FILM_CCM_TRIAL) {
                status = film_raw_ccm_trial("film-raw-ccm-trial/v1", &raw_isp);
                if (status == FILM_OK) options.raw_isp = &raw_isp;
            }
            if (status == FILM_OK) {
                if(settings.raw_calibration==FILM_REGISTER_WB){
                    status=film_shot_isp(&frame,&raw_isp);
                    if(status==FILM_OK)options.raw_isp=&raw_isp;
                    else room->failure_phase=frame.shot_wb[1]?"Shot CCM unavailable":"Shot WB unavailable";
                }
                options.raw_denoise=(isp_key>>8)*.01f;
                if(status==FILM_OK && options.raw_denoise>0 &&
                   !film_raw_noise_supported(frame.exposure_words[2],frame.exposure_words[5])){
                    room->failure_phase="RAW NR gain unavailable";
                    status=FILM_UNSUPPORTED;
                }
                if(status==FILM_OK){
                    if (interactive) app.shot_matrix = film_exposure_matrix_default();
                    film_raw_scene_free(scene);
                    status = film_raw_frame_scene(&frame, &options, scene);
                    options.raw_denoise=0;
                    if(status==FILM_OK && settings.raw_calibration==FILM_AUTO_BALANCE)
                        status=film_scene_auto_balance(scene);
                    if(status!=FILM_OK)film_raw_scene_free(scene);
                }
                if (status == FILM_OK) *calibration = isp_key;
                else if (interactive && !scene->pixels) { app.decoded_id = 0; app.darkroom_ready = false; }
            }
            options.raw_isp = NULL;
            film_frame_free(&frame);
        }
    } else status = open_darkroom_original(id, &frame);
    frame.recipe = settings.recipe;
    if(status==FILM_OK && frame.recipe.grain_amount>0){
        FilmRollPair pair={0};
        if(raw)status=film_roll_pair_index("film-roll-pair-index/v1",PREVIEWS,id,&pair);
        if(status==FILM_OK)frame.recipe.grain_seed=film_grain_seed(frame.recipe.grain_seed,
            raw?pair.source_crc:film_roll_source_crc(&frame.source),id);
    }
    if(status==FILM_OK && raw && settings.shot_curve_mode==3)
        status=film_scene_meter(scene,&options.meter_ev);
    if (status == FILM_OK && raw && settings.shot_curve_mode == 1) {
        FilmExposureMatrix reference = interactive ? app.shot_matrix : film_exposure_matrix_default();
        if (!reference.fitted) status = read_shot_reference(id, scene, &reference);
        if (status == FILM_OK) status = film_exposure_curve_apply(&reference.shot, &frame.recipe, &options);
        if (status == FILM_OK && interactive) app.shot_matrix = reference;
        if (status != FILM_OK) room->failure_phase = "Shot reference";
    }
    if (status == FILM_OK && frame.recipe.lut_id[0] && frame.recipe.profile.strength > 0) {
        unsigned look_index = find_look(frame.recipe.lut_id);
        if (!look_index) status = FILM_IO;
        else {
            const Look *look = &app.luts[look_index - 1];
            if (strcmp(app.preview_lut_key,look->key) || !app.preview_lut.samples) {
                film_lut_free(&app.preview_lut);
                app.preview_lut_key[0] = 0;
                status = load_look_lut(look, &app.preview_lut);
                if (status == FILM_OK) snprintf(app.preview_lut_key,sizeof app.preview_lut_key,"%s",look->key);
            }
            if (status == FILM_OK) {
                lut = &app.preview_lut;
                if (lut->has_transfer) {
                    frame.recipe.profile.input = lut->input;
                    frame.recipe.profile.output = lut->output;
                }
            }
        }
    }
    if (status == FILM_OK && !raw)
        status = load_camera_color(frame.camera, &camera_color, &options.camera_color);
    if (status == FILM_OK && app.grain_reference[settings.grain]) {
        static FilmGrainProfile profiles[FILM_GRAIN_COUNT];
        static bool loaded[FILM_GRAIN_COUNT];
        if (!loaded[settings.grain]) {
            FILE *file = fopen(grain_paths[settings.grain], "r");
            status = file ? film_grain_profile_load(file, &profiles[settings.grain]) : FILM_IO;
            if (file && fclose(file)) status = FILM_IO;
            loaded[settings.grain] = status == FILM_OK;
        }
        if (status == FILM_OK) options.grain_profile = &profiles[settings.grain];
    }
    if (status == FILM_OK && use_half) {
        status = film_raw_scene_preview_half(scene, &half);
        if (status == FILM_OK && frame.recipe.crop_positioned) {
            frame.recipe.crop_x /= 2;
            frame.recipe.crop_y /= 2;
        }
    }
    if (status == FILM_OK) {
        if (output_only)
            status = film_darkroom_render_output("film-darkroom-output-render/v1", room, &frame,
                                                raw ? scene : NULL, lut, &options);
        else if (raw)
            status = film_darkroom_scene_preview(room, use_half?&half:scene, &frame.recipe, lut, &options);
        else status = film_darkroom_preview(room, &frame, lut, &options);
    }
    if (timed)
        fprintf(app.log, "DARKROOM_TIMING id=%04u backend=%s half=%u status=%s preview_us=%" PRId64
            " output_us=%" PRId64 " cpu_prepare_us=%" PRId64 " upload_flush_us=%" PRId64
            " submit_us=%" PRId64 " sync_transfer_us=%" PRId64 " queue_wait_cache_us=%" PRId64
            " readback_layout_us=%" PRId64 " tiles=%u partitioned=%u\n",
            id, settings.grain_gpu ? "GPU" : "CPU", use_half, film_status_name(status),
            shutter_elapsed_us(started, shutter_ticks()), shutter_elapsed_us(0, gpu.output_ticks),
            shutter_elapsed_us(0, gpu.cpu_prepare_ticks), shutter_elapsed_us(0, gpu.upload_ticks),
            shutter_elapsed_us(0, gpu.submit_ticks), shutter_elapsed_us(0, gpu.transfer_ticks),
            shutter_elapsed_us(0, gpu.queue_wait_ticks), shutter_elapsed_us(0, gpu.layout_ticks),
            gpu.tiles, gpu.partitioned);
    if (status == FILM_OK && interactive) app.darkroom_preview_fast = use_half;
    if (status == FILM_OK && interactive && raw && settings.shot_curve_mode == 1)
        apply_raw_curve_preset(1);
    if (status == FILM_OK && interactive && !output_only) {
        show_image(&room->composition_view, FILM_601_FULL);
        snprintf(app.status, sizeof app.status, "%s %ux%u - not saved%s",
                 use_half?"Fast preview":"Preview",room->preview.width,room->preview.height,
                 !lut?"":lut->has_output_intent?(lut->scene_output?(frame.recipe.profile.strength>0?" / scene mapped":" / scene LUT off"):" / display"):lut->has_adapter?" / adapter":lut->has_transfer?" / CUBE tags":" / assumed profile");
    }
    film_raw_scene_free(&half);
    film_frame_free(&frame);
    return status;
}

#ifdef FILM_AE_PROBE
static C3D_RenderTarget *lab_top,*lab_bottom;
#include "pica_entry.inc"
#include "full_replay.inc"
#endif

static void preview_darkroom(bool output_only)
{
    if (!app.darkroom_ready) { update_status("Develop recipe", FILM_STATE, 0); return; }
    FilmRawScene *scene = app.decoded_id == app.darkroom_id ? &app.decoded_scene : NULL;
    FilmStatus status = render_darkroom(&app.room, app.darkroom_id, app.roll_preview_format, scene,
                                       &app.decoded_calibration, app.settings, output_only,NULL);
    if (status != FILM_OK) {
        snprintf(app.status,sizeof app.status,"Preview %s %s (%s)",app.room.failure_phase?app.room.failure_phase:"load",
                 film_status_name(status),app.settings.grain_gpu?"GPU":"CPU");
        film_log(app.log,app.status,status,0);
        film_darkroom_discard(&app.room);
    }
}

static void white_balance_input(u32 keys, u32 repeated)
{
    int red=app.room.pending_wb.red,blue=app.room.pending_wb.blue;
    if (repeated&KEY_LEFT) --red;
    if (repeated&KEY_RIGHT) ++red;
    if (repeated&KEY_UP) ++blue;
    if (repeated&KEY_DOWN) --blue;
    if (keys&KEY_Y) red=blue=0;
    if (keys&KEY_TOUCH) {
        touchPosition touch;hidTouchRead(&touch);
        if (touch.px>=84 && touch.px<236 && touch.py>=44 && touch.py<196) {
            red=(touch.px-84)/8-9; blue=9-(touch.py-44)/8;
        } else if (touch.py>=208) keys|=touch.px<160?KEY_A:KEY_X;
    }
    if (red<-9) red=-9;
    if (red>9) red=9;
    if (blue<-9) blue=-9;
    if (blue>9) blue=9;
    app.room.pending_wb.red=red;app.room.pending_wb.blue=blue;
    if (keys&KEY_X) {
        app.room.wb_editor=false;
    } else if (keys&KEY_A) {
        app.settings.recipe.white_balance=app.room.pending_wb;
        app.room.wb_editor=false;
        if (app.darkroom_ready && film_runtime_source_valid("film-darkroom-wb-preview/v1"))
            preview_darkroom(false);
    }
}

static FilmStatus save_versioned_jpeg(FilmDarkroom *room, unsigned id, char series)
{
    if (!id || id > MAX_PHOTOS) return FILM_INVALID;
    char filename[JPEG_NAME_BYTES], path[96];
    struct stat existing;
    for (unsigned revision = 1; revision <= MAX_PHOTOS; ++revision) {
        snprintf(filename, sizeof filename, "%c%04u-%04u.JPG", series, id, revision);
        snprintf(path, sizeof path, EXPORTS "%s", filename);
        if (stat(path, &existing) == 0) continue;
        if (errno != ENOENT) return FILM_IO;
        FilmStatus status = film_darkroom_finish(room, true, path);
        if (status == FILM_OK) {
            if (room == &app.room) memcpy(app.pending_export_name, filename, sizeof filename);
            snprintf(app.status, sizeof app.status, "JPEG saved %s", filename);
            film_log(app.log, app.status, status, 0);
        }
        return status;
    }
    return FILM_STATE;
}

static FilmStatus develop_roll_preset(unsigned id, FilmRawScene *scene, unsigned *calibration)
{
    if (!film_runtime_source_valid("film-roll-preset-develop/v1")) return FILM_STATE;
    FilmDarkroom output = {0};
    FilmPixelFormat format = scene->pixels ? FILM_RAW10_RGGB : FILM_YUYV;
    FilmStatus status = render_darkroom(&output, id, format, scene, calibration, app.batch_preset, true,NULL);
    if (status == FILM_OK) status = save_versioned_jpeg(&output, id, 'R');
    film_darkroom_discard(&output);
    if (app.log) fprintf(app.log, "source=film-roll-preset-develop/v1 id=%04u preset=%u status=%s\n",
                        id, app.roll_preset + 1, film_status_name(status));
    return status;
}

static void save_darkroom_preview(void)
{
    if (!app.darkroom_ready) {
        update_status("Roll SELECT: decode first", FILM_STATE, 0);
        return;
    }
    if (!app.room.preview.pixels || app.darkroom_preview_fast) {
        preview_darkroom(true);
        if(!app.room.preview.pixels||app.darkroom_preview_fast)return;
    }
    FilmStatus status = save_versioned_jpeg(&app.room, app.count ? app.darkroom_id : app.ui.selection + 1,
                                           app.count ? 'R' : 'V');
    film_darkroom_discard(&app.room);
    if (status != FILM_OK) update_status("Save preview", status, 0);
}

static void y2r_check(void)
{
    FilmFrame frame = {0};
    FilmImage cpu = {0};
    FilmStatus status = film_mock_capture(&frame);
    if (status == FILM_OK) status = film_rgb24(&frame.source, FILM_601_FULL, &cpu);
    if (status == FILM_OK) {
        static const unsigned lines[] = {2, 4, 8};
        char outcomes[3][16];
        for (unsigned test = 0; test < 3; ++test) {
            FilmImage gpu = {0};
            uint32_t rc = 0;
            status = film_y2r_convert(&frame.source, FILM_601_FULL, lines[test], &gpu, &rc);
            if (status == FILM_OK) {
                unsigned max = 0;
                uint64_t sum = 0;
                for (size_t i = 0; i < (size_t)640 * 480 * 3; ++i) {
                    unsigned difference = abs((int)gpu.pixels[i] - cpu.pixels[i]);
                    if (difference > max) max = difference;
                    sum += difference;
                }
                if (app.log) fprintf(app.log, "Y2R %u lines max=%u mean=%.3f\n",
                                     lines[test], max, sum / (640.0 * 480 * 3));
                snprintf(outcomes[test], sizeof outcomes[test], "max %u", max);
                if (max > 4) status = FILM_DEVICE;
            } else {
                snprintf(outcomes[test], sizeof outcomes[test], "%s",
                         status == FILM_DEVICE && !rc ? "timeout" : film_status_name(status));
            }
            char operation[32];
            snprintf(operation, sizeof operation, "Y2R %u lines %s", lines[test], outcomes[test]);
            film_log(app.log, operation, status, rc);
            film_image_free(&gpu);
        }
        snprintf(app.y2r_status, sizeof app.y2r_status, "Y2R  2:%s  4:%s  8:%s",
                 outcomes[0], outcomes[1], outcomes[2]);
    } else {
        snprintf(app.y2r_status, sizeof app.y2r_status, "Y2R setup: %s", film_status_name(status));
        film_log(app.log, "Y2R setup", status, 0);
    }
    film_frame_free(&frame);
    film_image_free(&cpu);
}

static FilmStatus measure_frames(FilmCamera *camera, bool keep_stream, FilmCaptureTiming *times, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        FilmFrame frame = {0};
        FilmStatus status = film_camera_measure(camera, &frame, keep_stream, &times[i]);
        if (status == FILM_OK && (frame.camera != camera->sensor || frame.source.width != 640 ||
                                  frame.source.height != 480 || frame.source.format != FILM_YUYV))
            status = FILM_CORRUPT;
        film_frame_free(&frame);
        if (status != FILM_OK) return status;
    }
    return FILM_OK;
}

static unsigned median_index(const FilmCaptureTiming times[3])
{
    unsigned order[] = {0, 1, 2};
    for (unsigned i = 1; i < 3; ++i) {
        for (unsigned j = i; j > 0 && times[order[j]].total_us < times[order[j - 1]].total_us; --j) {
            unsigned index = order[j];
            order[j] = order[j - 1];
            order[j - 1] = index;
        }
    }
    return order[1];
}

static void camera_probe(void)
{
    film_camera_close(&app.camera);
    app.live = false;
    memset(app.probe_rows, 0, sizeof app.probe_rows);
    app.probe_title = "CAM timing, milliseconds";
    for (FilmSensor sensor = FILM_CAMERA_REAR1; sensor <= FILM_CAMERA_FRONT; ++sensor) {
        unsigned row = 2 * (sensor - FILM_CAMERA_REAR1);
        FilmCamera camera = {0};
        FilmCaptureTiming one[3], warm[4];
        FilmStatus status = film_camera_open(&camera, FILM_YUYV, sensor);
        if (status == FILM_OK) status = measure_frames(&camera, false, one, 3);
        if (status == FILM_OK) {
            const FilmCaptureTiming *sample = &one[median_index(one)];
            snprintf(app.probe_rows[row], sizeof app.probe_rows[row], "%s OK: first %u, single %u",
                     sensors[sensor], one[0].total_us / 1000, sample->total_us / 1000);
            snprintf(app.probe_rows[row + 1], sizeof app.probe_rows[row + 1], "prep %.1f arm %.1f wait %.1f end %.1f",
                     sample->setup_us / 1000.0, sample->arm_us / 1000.0,
                     sample->wait_us / 1000.0, sample->finish_us / 1000.0);
            status = measure_frames(&camera, true, warm, 4);
            size_t used = strlen(app.probe_rows[row]);
            if (status == FILM_OK) {
                unsigned minimum = warm[1].total_us;
                for (unsigned i = 2; i < 4; ++i)
                    if (warm[i].total_us < minimum) minimum = warm[i].total_us;
                snprintf(app.probe_rows[row] + used, sizeof app.probe_rows[row] - used,
                         ", warm %u/%u", minimum / 1000, warm[1 + median_index(warm + 1)].total_us / 1000);
            } else {
                snprintf(app.probe_rows[row] + used, sizeof app.probe_rows[row] - used,
                         ", warm %s", film_status_name(status));
            }
        } else {
            snprintf(app.probe_rows[row], sizeof app.probe_rows[row], "%s %s 0x%08" PRIx32,
                     sensors[sensor], film_status_name(status), camera.last_result);
        }
        film_camera_close(&camera);
        if (app.log) fprintf(app.log, "%s\n%s\n", app.probe_rows[row], app.probe_rows[row + 1]);
    }
    if (app.log) fflush(app.log);
    FilmFrame preview = {0};
    if (film_mock_capture(&preview) == FILM_OK) show_image(&preview.source, FILM_601_FULL);
    film_frame_free(&preview);
}

static FilmStatus lut_probe(const FilmFrame *frame, unsigned size, uint64_t *elapsed)
{
    FilmLut lut = {.size = size, .max = {1, 1, 1}};
    if (size) {
        lut.samples = malloc((size_t)size * size * size * sizeof *lut.samples);
        if (!lut.samples) return FILM_NOMEM;
        FilmRgb *sample = lut.samples;
        for (unsigned b = 0; b < size; ++b)
            for (unsigned g = 0; g < size; ++g)
                for (unsigned r = 0; r < size; ++r) {
                    float red = (float)r / (size - 1), blue = (float)b / (size - 1);
                    *sample++ = (FilmRgb){red * red, (float)g / (size - 1), blue * blue};
                }
    }
    FilmImage output = {0};
    uint64_t start = ticks(NULL);
    FilmStatus status = film_develop(frame, size ? &lut : NULL, &output);
    *elapsed = ticks(NULL) - start;
    film_image_free(&output);
    film_lut_free(&lut);
    return status;
}

static void gpu_resize_probe(void)
{
    enum { INPUT = 256, OUTPUT = 512, READ_BYTES = OUTPUT * OUTPUT * 4 };
    FilmImage input = {0}, cpu = {0};
    C3D_Tex texture;
    bool texture_ready = C3D_TexInit(&texture, INPUT, INPUT, GPU_RGBA8);
    C3D_RenderTarget *target = C3D_RenderTargetCreate(OUTPUT, OUTPUT, GPU_RB_RGBA8, -1);
    uint8_t *readback = linearMemAlign(READ_BYTES, 0x80);
    FilmStatus status = film_image_alloc(&input, INPUT, INPUT, FILM_RGB24);
    if (!texture_ready || !target || !readback || status != FILM_OK) {
        snprintf(app.probe_rows[3], sizeof app.probe_rows[3], "GPU benchmark allocation failed");
        goto cleanup;
    }
    for (unsigned y = 0; y < INPUT; ++y)
        for (unsigned x = 0; x < INPUT; ++x) {
            uint8_t *pixel = input.pixels + (y * INPUT + x) * 3;
            pixel[0] = x;
            pixel[1] = y < INPUT / 2 ? 2 * y : 2 * (INPUT - 1 - y);
            pixel[2] = 80 + x / 4;
        }
    uint64_t start = ticks(NULL);
    status = film_resize(&input, OUTPUT, OUTPUT, FILM_BILINEAR, &cpu);
    uint64_t cpu_us = ticks(NULL) - start;
    if (status != FILM_OK) {
        snprintf(app.probe_rows[3], sizeof app.probe_rows[3], "CPU resize: %s", film_status_name(status));
        goto cleanup;
    }
    C3D_TexSetFilter(&texture, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&texture, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    start = ticks(NULL);
    uint8_t *tiles = texture.data;
    for (unsigned y = 0; y < INPUT; ++y)
        for (unsigned x = 0; x < INPUT; ++x) {
            const uint8_t *pixel = input.pixels + (y * INPUT + x) * 3;
            uint8_t *tile = tiles + swizzle(x, INPUT - 1 - y, INPUT) * 4;
            tile[0] = 255;
            tile[1] = pixel[2];
            tile[2] = pixel[1];
            tile[3] = pixel[0];
        }
    C3D_TexFlush(&texture);
    uint64_t upload_us = ticks(NULL) - start;
    if (R_FAILED(GSPGPU_FlushDataCache(readback, READ_BYTES)) || !C3D_FrameBegin(0)) {
        snprintf(app.probe_rows[3], sizeof app.probe_rows[3], "GPU benchmark setup failed");
        goto cleanup;
    }
    start = ticks(NULL);
    static const Tex3DS_SubTexture sub = {INPUT, INPUT, 0, 1, 1, 0};
    C2D_TargetClear(target, 0);
    C2D_SceneBegin(target);
    C2D_DrawImageAt((C2D_Image){&texture, &sub}, 0, 0, 0, NULL, 2, 2);
    C3D_FrameEnd(0);
    u32 dims = GX_BUFFER_DIM(OUTPUT, OUTPUT);
    C3D_SyncDisplayTransfer(target->frameBuf.colorBuf, dims, (u32 *)readback, dims,
                           GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                           GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
    Result rc = GSPGPU_InvalidateDataCache(readback, READ_BYTES);
    uint64_t gpu_us = ticks(NULL) - start;
    if (R_FAILED(rc)) {
        snprintf(app.probe_rows[3], sizeof app.probe_rows[3], "GPU readback error 0x%08" PRIx32, (uint32_t)rc);
        goto cleanup;
    }
    unsigned max = 0;
    for (unsigned i = 0; i < OUTPUT * OUTPUT; ++i)
        for (unsigned c = 0; c < 3; ++c) {
            unsigned difference = abs((int)readback[i * 4 + 3 - c] - cpu.pixels[i * 3 + c]);
            if (difference > max) max = difference;
        }
    snprintf(app.probe_rows[3], sizeof app.probe_rows[3], "Bilinear 256 > 512, CPU %.1f ms", cpu_us / 1000.0);
    snprintf(app.probe_rows[4], sizeof app.probe_rows[4], "GPU + read %.1f ms, upload %.1f ms",
             gpu_us / 1000.0, upload_us / 1000.0);
    snprintf(app.probe_rows[5], sizeof app.probe_rows[5], "GPU vs CPU max error %u", max);
cleanup:
    if (target) C3D_RenderTargetDelete(target);
    if (texture_ready) C3D_TexDelete(&texture);
    if (readback) linearFree(readback);
    film_image_free(&cpu);
    film_image_free(&input);
}

static void acceleration_probe(void)
{
    memset(app.probe_rows, 0, sizeof app.probe_rows);
    app.probe_title = "CPU LUT / GPU resize";
    FilmFrame frame = {.recipe = film_default_recipe()};
    FilmStatus setup = film_mock_capture(&frame);
    static const unsigned sizes[] = {0, 33, 65};
    for (unsigned i = 0; i < 3; ++i) {
        uint64_t elapsed = 0;
        FilmStatus status = setup == FILM_OK ? lut_probe(&frame, sizes[i], &elapsed) : setup;
        snprintf(app.probe_rows[i], sizeof app.probe_rows[i], "VGA CPU LUT %u: %.1f ms (%s)",
                 sizes[i], elapsed / 1000.0, film_status_name(status));
    }
    film_frame_free(&frame);
    gpu_resize_probe();
    if (app.log) {
        for (unsigned i = 0; i < 6; ++i) fprintf(app.log, "%s\n", app.probe_rows[i]);
        fflush(app.log);
    }
}

static void develop_quality_probe(void)
{
    app.probe_title = "Develop quality";
    memset(app.probe_rows, 0, sizeof app.probe_rows);
    FilmImage fixture = {0};
    FilmStatus status = film_image_alloc(&fixture, 640, 480, FILM_RGB24);
    if (status != FILM_OK) {
        snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "Fixture %s", film_status_name(status));
        return;
    }
    for (unsigned y = 0; y < fixture.height; ++y)
        for (unsigned x = 0; x < fixture.width; ++x) {
            uint8_t *p = fixture.pixels + ((size_t)y * fixture.width + x) * 3;
            p[0] = x * 255 / (fixture.width - 1);
            p[1] = y * 255 / (fixture.height - 1);
            p[2] = ((x / 7) ^ (y / 11)) & 1 ? 220 : 20;
        }
    for (unsigned i = 0; i < 2; ++i) {
        FilmResizeQuality q = {0};
        status = film_3ds_resize_quality(&fixture, i + 3, &q);
        unsigned row = i * 3;
        const char *name = i ? "2x" : "1.5x";
        if (status != FILM_OK || q.gpu_error) {
            snprintf(app.probe_rows[row], sizeof app.probe_rows[0], "%s failed after %u tiles: %s", name,
                     q.tiles, status == FILM_OK ? q.gpu_error : film_status_name(status));
        } else {
            snprintf(app.probe_rows[row], sizeof app.probe_rows[0], "%s %s max %u p99 %u seam %u",
                     name, q.gpu_accepted ? "PASS" : "CHECK", q.max_error, q.p99_error, q.seam_error);
            snprintf(app.probe_rows[row + 1], sizeof app.probe_rows[0],
                     "Sample %u MAE %.2f GPU/CPU %.0f/%.0f ms",
                     q.sample_max, q.mean_error, q.gpu_us / 1000.0, q.cpu_us / 1000.0);
            snprintf(app.probe_rows[row + 2], sizeof app.probe_rows[0], "Pixels >4: %u   peak: %u,%u",
                     q.over_four, q.peak_x, q.peak_y);
        }
    }
    film_image_free(&fixture);
    if (app.log) {
        for (unsigned i = 0; i < 6; ++i) fprintf(app.log, "%s\n", app.probe_rows[i]);
        fflush(app.log);
    }
}

static void layer_quality_probe(void)
{
    app.probe_title = "PICA three-layer blend";
    memset(app.probe_rows, 0, sizeof app.probe_rows);
    for (unsigned i = 0; i < 2; ++i) {
        FilmLayerQuality q;
        unsigned side = 256u << i, row = i * 3;
        const char *error = film_3ds_layer_quality(side, &q);
        if (error) {
            snprintf(app.probe_rows[row], sizeof app.probe_rows[0], "%u blend failed: %s", side, error);
            continue;
        }
        snprintf(app.probe_rows[row], sizeof app.probe_rows[0], "%u %s max %u  p99 %u  MAE %.2f", side,
                 q.max_error <= 2 && q.p99_error <= 1 ? "PASS" : "CHECK", q.max_error, q.p99_error, q.mean_error);
        snprintf(app.probe_rows[row + 1], sizeof app.probe_rows[0], "CPU prepare + upload %.2f ms", q.prepare_us / 1000.0);
        snprintf(app.probe_rows[row + 2], sizeof app.probe_rows[0], "GPU + read %.2f / CPU %.2f ms",
                 q.gpu_us / 1000.0, q.cpu_us / 1000.0);
    }
    if (app.log) {
        for (unsigned i = 0; i < 6; ++i) if (app.probe_rows[i][0]) fprintf(app.log, "%s\n", app.probe_rows[i]);
        fflush(app.log);
    }
}

static FilmStatus native_median(FilmCamera *camera, FilmImage *image, unsigned *time_us)
{
    FilmCaptureTiming times[3];
    for (unsigned i = 0; i < 3; ++i) {
        FilmStatus status = film_camera_receive(camera, image, false, &times[i]);
        if (status != FILM_OK) return status;
    }
    *time_us = times[median_index(times)].total_us;
    return FILM_OK;
}

static void native_color_probe(const FilmImage *raw, FilmYuv matrix, bool recommended)
{
    enum { RGB_BYTES = 640 * 480 * 3, FIRST_FILL = 0xa5, SECOND_FILL = 0x5a };
    static const char *const matrices[] = {"601 full", "601 limited", "709 full", "709 limited"};
    FilmImage rgb = {0}, bgr = {640, 480, FILM_RGB24, linearMemAlign(RGB_BYTES, 0x80)};
    uint64_t start = ticks(NULL);
    FilmStatus cpu = film_rgb24(raw, matrix, &rgb);
    uint64_t cpu_us = ticks(NULL) - start;
    uint32_t rc = 0;
    if (bgr.pixels) memset(bgr.pixels, FIRST_FILL, RGB_BYTES);
    start = ticks(NULL);
    FilmStatus y2r = bgr.pixels ? film_y2r_transfer(raw, matrix, 2, &bgr, &rc) : FILM_NOMEM;
    uint64_t y2r_us = ticks(NULL) - start;
    snprintf(app.probe_rows[3], sizeof app.probe_rows[3], "%s %s | CPU %s %.1f ms",
             recommended ? "CAM" : "Default", matrices[matrix], film_status_name(cpu), cpu_us / 1000.0);
    if (y2r == FILM_OK && cpu == FILM_OK) {
        unsigned max = 0, peak = 0, sum = 0, bad = 0;
        for (unsigned i = 0; i < RGB_BYTES; i += 3)
            for (unsigned c = 0; c < 3; ++c) {
                unsigned error = abs((int)bgr.pixels[i + 2 - c] - rgb.pixels[i + c]);
                if (error > max) { max = error; peak = i / 3; }
                if (error > 4) ++bad;
                sum += error;
            }
        snprintf(app.probe_rows[4], sizeof app.probe_rows[4], "Y2R direct %.1f ms | max %u mean %.2f",
                 y2r_us / 1000.0, max, sum / (double)RGB_BYTES);
        uint8_t *first = malloc(RGB_BYTES);
        if (first) {
            memcpy(first, bgr.pixels, RGB_BYTES);
            memset(bgr.pixels, SECOND_FILL, RGB_BYTES);
            y2r = film_y2r_transfer(raw, matrix, 2, &bgr, &rc);
            if (y2r == FILM_OK) {
                unsigned changed = 0, untouched = 0;
                for (unsigned i = 0; i < RGB_BYTES; ++i) {
                    if (first[i] != bgr.pixels[i]) ++changed;
                    if (first[i] == FIRST_FILL && bgr.pixels[i] == SECOND_FILL) ++untouched;
                }
                snprintf(app.probe_rows[5], sizeof app.probe_rows[5], ">4:%u diff:%u unwritten:%u y:%u",
                         bad, changed, untouched, peak / 640);
                if (app.log) fprintf(app.log, "Y2R peak (%u,%u)\n", peak % 640, peak / 640);
            } else {
                snprintf(app.probe_rows[5], sizeof app.probe_rows[5], "Y2R repeat %s 0x%08" PRIx32,
                         film_status_name(y2r), rc);
            }
            free(first);
        } else {
            snprintf(app.probe_rows[5], sizeof app.probe_rows[5], "Y2R repeat: no memory");
        }
    } else {
        snprintf(app.probe_rows[4], sizeof app.probe_rows[4], "Y2R %s %.1f ms 0x%08" PRIx32,
                 film_status_name(y2r), y2r_us / 1000.0, rc);
    }
    if (bgr.pixels) linearFree(bgr.pixels);
    film_image_free(&rgb);
}

static void native_camera_probe(FilmSensor sensor)
{
    film_camera_close(&app.camera);
    app.live = false;
    memset(app.probe_rows, 0, sizeof app.probe_rows);
    app.probe_title = "Native CAM / direct Y2R";
    FilmImage raw = {640, 480, FILM_YUYV, linearMemAlign(640 * 480 * 2, 0x80)};
    if (!raw.pixels) {
        snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "CAM DMA allocation failed");
        return;
    }
    FilmCamera camera = {0};
    unsigned us = 0;
    FilmStatus status = film_camera_open(&camera, raw.format, sensor);
    if (status == FILM_OK) status = native_median(&camera, &raw, &us);
    snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "%s YUYV default: %s %.1f ms",
             sensors[sensor], film_status_name(status), us / 1000.0);
    if (status == FILM_OK) {
        FilmYuv matrix = FILM_601_FULL;
        bool recommended = film_camera_yuv_matrix(&camera, &matrix) == FILM_OK;
        native_color_probe(&raw, matrix, recommended);
        us = 0;
        status = film_camera_request_30fps(&camera);
        if (status == FILM_OK) status = native_median(&camera, &raw, &us);
        snprintf(app.probe_rows[1], sizeof app.probe_rows[1], "YUYV request 30 fps: %s %.1f ms",
                 film_status_name(status), us / 1000.0);
    }
    film_camera_close(&camera);
    raw.format = FILM_RGB565_LE;
    us = 0;
    status = film_camera_open(&camera, raw.format, sensor);
    if (status == FILM_OK) status = native_median(&camera, &raw, &us);
    snprintf(app.probe_rows[2], sizeof app.probe_rows[2], "CAM RGB565 default: %s %.1f ms",
             film_status_name(status), us / 1000.0);
    film_camera_close(&camera);
    if (status == FILM_OK) show_image(&raw, FILM_601_FULL);
    linearFree(raw.pixels);
    if (app.log) {
        for (unsigned i = 0; i < 6; ++i) fprintf(app.log, "%s\n", app.probe_rows[i]);
        fflush(app.log);
    }
}

static void text_at(float x, float y, float scale, u32 color, const char *message)
{
    C2D_Text text;
    C2D_TextParse(&text, app.text, message);
    C2D_TextOptimize(&text);
    C2D_DrawText(&text, C2D_WithColor, x, y, 0.5f, scale, scale, color);
}

static void darkroom_value(FilmDarkroomRow row, char *value, size_t size)
{
    const FilmRecipe *r = &app.settings.recipe;
    unsigned w = 0, h = 0;
    FilmRect crop = {0};
    switch (row) {
    case DARKROOM_ASPECT: snprintf(value, size, "%s", aspect_names[r->aspect]); break;
    case DARKROOM_COMPOSITION: snprintf(value,size,"%u%%",r->crop_percent?r->crop_percent:100); break;
    case DARKROOM_WB:
        if (r->white_balance.kelvin) snprintf(value,size,"%u K",r->white_balance.kelvin);
        else snprintf(value,size,"Original");
        break;
    case DARKROOM_WB_SHIFT: snprintf(value,size,"R%+d B%+d >",r->white_balance.red,r->white_balance.blue); break;
    case DARKROOM_SIZE:
        film_scaled_dims(app.source_width, app.source_height, r->scale, &w, &h);
        film_crop_rect(w, h, r->aspect, &crop);
        snprintf(value, size, "%ux%u %s", crop.width, crop.height, scale_names[r->scale]); break;
    case DARKROOM_LOOK: {
        unsigned look=find_look(r->lut_id);
        const char *name=look?app.luts[look-1].name:r->lut_id[0]?r->lut_id:"Neutral";
        size_t length = strlen(name);
        if (length > 5 && !strcasecmp(name + length - 5, ".cube")) length -= 5;
        snprintf(value, size, "%.*s", (int)length, name); break;
    }
    case DARKROOM_EXPOSURE: snprintf(value, size, "%+.2f EV", r->input_tone.value[FILM_TONE_EV]); break;
    case DARKROOM_HIGHLIGHTS: snprintf(value, size, "%+.0f", r->output_tone.value[FILM_TONE_HIGH] * 5); break;
    case DARKROOM_MIDTONES: snprintf(value, size, "%+.0f", r->output_tone.value[FILM_TONE_MID] * 5); break;
    case DARKROOM_SHADOWS: snprintf(value, size, "%+.0f", r->output_tone.value[FILM_TONE_SHADOWS] * 5); break;
    case DARKROOM_GRAIN_AMOUNT: snprintf(value, size, "%.0f%%", r->grain_amount * 100); break;
    case DARKROOM_GRAIN_BACKEND:snprintf(value,size,"%s",app.settings.grain_gpu?"GPU mix":"CPU");break;
    case DARKROOM_RAW_CALIBRATION:snprintf(value,size,"%s",
        app.settings.raw_calibration==FILM_CCM_TRIAL?"CCM trial":
        app.settings.raw_calibration==FILM_REGISTER_WB?"Shot WB+CCM":
        app.settings.raw_calibration==FILM_AUTO_BALANCE?"Auto WB+CCM":"Off");break;
    case DARKROOM_RAW_CURVE:snprintf(value,size,"%s",
        app.darkroom_ready && app.roll_preview_format!=FILM_RAW10_RGGB?"RAW only":
        app.settings.shot_curve_mode==3?"Meter":app.settings.shot_curve_mode==2?"Custom":app.settings.shot_curve_mode?"Shot (approx)":"Neutral");break;
    case DARKROOM_RAW_SHADOWS:snprintf(value,size,"%+.1f EV",app.settings.raw_shadows);break;
    case DARKROOM_RAW_MIDTONES:snprintf(value,size,"%+.1f EV",app.settings.raw_midtones);break;
    case DARKROOM_RAW_HIGHLIGHTS:snprintf(value,size,"%+.1f EV",app.settings.raw_highlights);break;
    case DARKROOM_RAW_SHOULDER:
        if(app.roll_preview_format==FILM_RAW10_RGGB && !strcmp(app.preview_lut_key,r->lut_id) &&
           film_lut_bypasses_raw_shoulder(&app.preview_lut,r))snprintf(value,size,"LUT bypass");
        else snprintf(value,size,"%s%.2f",app.settings.raw_shoulder?"Knee ":"Off ",app.settings.raw_shoulder);
        break;
    case DARKROOM_RAW_LOCAL:snprintf(value,size,"%.0f%%",app.settings.raw_local*100);break;
    case DARKROOM_DENOISE:snprintf(value,size,"%.0f%%",app.settings.chroma_denoise*100);break;
    case DARKROOM_GRAIN_SIZE:snprintf(value,size,"%.2fx",app.settings.grain_size);break;
    case DARKROOM_GRAIN_SHADOW:snprintf(value,size,"%.1f",app.settings.grain_shadow);break;
    case DARKROOM_GRAIN_MID:snprintf(value,size,"%.1f",app.settings.grain_mid);break;
    case DARKROOM_GRAIN_HIGH:snprintf(value,size,"%.1f",app.settings.grain_highlight);break;
    case DARKROOM_GRAIN_KIND: snprintf(value, size, "%s", app.grain_reference[app.settings.grain] ?
        grain_stock_names[app.settings.grain] : grain_names[app.settings.grain]); break;
    case DARKROOM_SATURATION: snprintf(value, size, "%+.0f%%", r->tone.value[FILM_TONE_SATURATION] * 100); break;
    case DARKROOM_SHARPNESS: snprintf(value, size, "%+d", r->sharpness); break;
    case DARKROOM_STRENGTH: snprintf(value, size, "%.0f%%", r->profile.strength * 100); break;
    case DARKROOM_RESAMPLING: snprintf(value, size, "%s", r->filter == FILM_BILINEAR ? "Bilinear" : "Bicubic"); break;
    case DARKROOM_HALATION: snprintf(value, size, "%s", app.settings.halation ? "ON" : "OFF"); break;
    default: value[0] = 0; break;
    }
}

static void draw_darkroom(u32 bg, u32 fg, u32 gold, u32 dim)
{
    char line[80], value[64];
    for (unsigned visible = 0; visible < FILM_DARKROOM_VISIBLE_ROWS; ++visible) {
        unsigned index = app.room.first_row + visible;
        if (index >= DARKROOM_ROW_COUNT) break;
        FilmDarkroomRow row = (FilmDarkroomRow)index;
        float y = FILM_DARKROOM_ROW_Y + visible * FILM_DARKROOM_ROW_HEIGHT;
        bool selected = row == app.room.row;
        C2D_DrawRectSolid(10, y, 0.1f, 300, FILM_DARKROOM_ROW_HEIGHT - 1, selected ? gold : dim);
        text_at(16, y - 1, 0.62f, selected ? bg : fg, film_darkroom_label(row));
        if (row == DARKROOM_SAVE_PRESET) {
            snprintf(line, sizeof line, "%s", !app.darkroom_preset ? "[normal]  yes (locked)" :
                     app.preset_confirm ? "normal  [yes]" : "[normal]  yes");
        } else {
            darkroom_value(row, value, sizeof value);
            snprintf(line, sizeof line, "[%.18s]", value);
        }
        text_at(133, y - 1, 0.62f, selected ? bg : fg, line);
    }
#ifdef FILM_AE_PROBE
    if(app.room.row==DARKROOM_GRAIN_BACKEND)
        text_at(12,184,.45f,gold,"Y: PICA   SELECT+Y: DNG to JPG   B: stop");
    else
#endif
    text_at(12, 184, 0.45f, fg, "^v Row  <> Edit  B+Pad Pan  A View  SELECT JPG");
    if (app.preset_confirm) {
        C2D_DrawRectSolid(18, 79, .6f, 284, 78, bg);
        snprintf(line, sizeof line, "Save preset %u?", app.darkroom_preset + 1);
        text_at(30, 90, .65f, gold, line);
        text_at(30, 123, .48f, fg, "RIGHT: save   Other keys: cancel");
    }
}

static void draw_white_balance(u32 bg,u32 fg,u32 gold)
{
    static u32 swatches[361];
    static unsigned cached_kelvin=UINT32_MAX;
    if(cached_kelvin!=app.room.pending_wb.kelvin){
        FilmRgb colors[361];
        if(film_white_balance_swatch_grid(app.room.pending_wb.kelvin,colors)==FILM_OK){
            for(unsigned i=0;i<361;++i){
                float r=fminf(1,fmaxf(0,colors[i].r));
                float g=fminf(1,fmaxf(0,colors[i].g));
                float b=fminf(1,fmaxf(0,colors[i].b));
                swatches[i]=C2D_Color32((u8)(r*255+.5f),(u8)(g*255+.5f),(u8)(b*255+.5f),255);
            }
            cached_kelvin=app.room.pending_wb.kelvin;
        }
    }
    char line[80];
    text_at(12,8,.7f,gold,"WHITE BALANCE SHIFT");
    snprintf(line,sizeof line,"R:%+d  B:%+d",app.room.pending_wb.red,app.room.pending_wb.blue);
    text_at(100,25,.53f,fg,line);
    for (int y=0;y<19;++y) for (int x=0;x<19;++x)
        C2D_DrawRectSolid(84+x*8,44+y*8,.1f,8,8,swatches[y*19+x]);
    int x=84+(app.room.pending_wb.red+9)*8,y=44+(9-app.room.pending_wb.blue)*8;
    C2D_DrawRectSolid(x-1,y-1,.2f,10,1,fg);C2D_DrawRectSolid(x-1,y+8,.2f,10,1,fg);
    C2D_DrawRectSolid(x-1,y-1,.2f,1,10,fg);C2D_DrawRectSolid(x+8,y-1,.2f,1,10,fg);
    C2D_DrawRectSolid(x+2,y+2,.3f,4,4,bg);
    text_at(20,110,.53f,fg,"R-");text_at(254,110,.53f,fg,"R+");
    text_at(241,48,.53f,fg,"B+");text_at(241,179,.53f,fg,"B-");
    text_at(12,197,.42f,fg,"Arrows: shift  Y: reset");
    text_at(12,213,.53f,gold,"A: apply & preview     X: cancel");
}

static void draw_composition(float x,float y,float w,float h,u32 gold)
{
    if (app.ui.page!=FILM_DARKROOM || !app.source_width || !app.source_height || app.probe_title) return;
    FilmRect rect;
    if (film_composition_rect(app.source_width,app.source_height,&app.settings.recipe,&rect)!=FILM_OK) return;
    float sx=w/app.source_width,sy=h/app.source_height;
    float left=x+rect.x*sx,top=y+rect.y*sy,right=left+rect.width*sx,bottom=top+rect.height*sy;
    u32 shade=C2D_Color32(0,0,0,80);
    C2D_DrawRectSolid(x,y,.1f,w,top-y,shade);
    C2D_DrawRectSolid(x,bottom,.1f,w,y+h-bottom,shade);
    C2D_DrawRectSolid(x,top,.1f,left-x,bottom-top,shade);
    C2D_DrawRectSolid(right,top,.1f,x+w-right,bottom-top,shade);
    C2D_DrawRectSolid(left,top,.2f,right-left,1,gold);C2D_DrawRectSolid(left,bottom-1,.2f,right-left,1,gold);
    C2D_DrawRectSolid(left,top,.2f,1,bottom-top,gold);C2D_DrawRectSolid(right-1,top,.2f,1,bottom-top,gold);
}

/* ROLL_DRAW_BEGIN */
static void draw_header_tab(unsigned x, unsigned width, const char *label, bool active,
                            u32 bg, u32 fg, u32 gold, u32 dim)
{
    C2D_DrawRectSolid(x, HEADER_Y, .1f, width - 2, HEADER_HEIGHT, active ? gold : dim);
    text_at(x + 8, HEADER_Y + 3, .59f, active ? bg : fg, label);
}

static void draw_roll(u32 bg,u32 fg,u32 gold,u32 dim)
{
    char line[80];
    if (app.export_delete_count) {
        C2D_DrawRectSolid(12,50,.4f,296,150,bg);
        snprintf(line, sizeof line, "DELETE %zu JPG?", app.export_delete_count);
        text_at(24,64,.65f,gold,line);
        if (app.export_delete_count == 1 && !app.marked_export_count)
            text_at(24,95,.62f,fg,app.exports[app.export_selection].name);
        text_at(24,124,.5f,fg,"RAW originals are kept");
        text_at(24,165,.58f,gold,"A: delete       X: cancel");
        return;
    }
    if (app.roll.deleting) {
        C2D_DrawRectSolid(12,50,.4f,296,150,bg);
        text_at(24,64,.65f,gold,"DELETE ORIGINAL?");
        snprintf(line,sizeof line,"Photo #%04u original",app.roll.pending_id);
        text_at(24,95,.62f,fg,line);
        text_at(24,124,.5f,fg,"Exported JPEGs are kept");
        text_at(24,165,.58f,gold,"A: delete       X: cancel");
        return;
    }
    draw_header_tab(HEADER_X, ROLL_TAB_WIDTH, "RAW", !app.roll_jpg, bg, fg, gold, dim);
    draw_header_tab(HEADER_X + ROLL_TAB_WIDTH, ROLL_TAB_WIDTH, "JPG", app.roll_jpg, bg, fg, gold, dim);
    if (!app.roll_jpg) {
        snprintf(line, sizeof line, "%u", app.roll_preset + 1);
        draw_header_tab(ROLL_ID_X, ROLL_TAB_WIDTH, line, true, bg, fg, gold, dim);
        film_roll_sync(&app.roll,&app.ui);
    }
    size_t count = app.roll_jpg ? app.export_count : app.count;
    size_t first = app.roll_jpg ? app.export_first : app.roll.first;
    size_t selection = app.roll_jpg ? app.export_selection : app.ui.selection;
    if (count) text_at(20,62,.62f,fg,app.roll_jpg ? app.exports[selection].name : app.roll_file_name);
    size_t visible = count > first ? count - first : 0;
    if (visible > ROLL_VISIBLE_TEXTURES) visible = ROLL_VISIBLE_TEXTURES;
    unsigned rows = visible ? (unsigned)(visible+FILM_ROLL_COLUMNS-1)/FILM_ROLL_COLUMNS : 1;
    for (unsigned slot = 0; slot < rows*FILM_ROLL_COLUMNS; ++slot) {
        size_t index = first + slot;
        float x = FILM_ROLL_GRID_X+(slot%FILM_ROLL_COLUMNS)*FILM_ROLL_CELL;
        float y = FILM_ROLL_GRID_Y+(slot/FILM_ROLL_COLUMNS)*FILM_ROLL_CELL;
        bool valid = slot < visible, selected = valid && index == selection;
        if (selected) C2D_DrawRectSolid(x-3,y-3,.1f,FILM_ROLL_SQUARE+6,FILM_ROLL_SQUARE+6,C2D_Color32(88,194,99,255));
        C2D_DrawRectSolid(x,y,.2f,FILM_ROLL_SQUARE,FILM_ROLL_SQUARE,valid?gold:dim);
        if (!valid) continue;
        size_t id = app.roll_jpg ? index + 1 : app.photos[index];
        RollThumbnail *thumb = &app.thumbnails[slot];
        if(thumb->ready&&thumb->id==id){
            const Tex3DS_SubTexture sub={24,18,0,1,1,1.0f-ROLL_TEX_ROWS/(float)ROLL_TEX_SIDE};
            C2D_DrawImageAt((C2D_Image){&thumb->texture,&sub},x,y+3,.3f,NULL,1,1);
        }else text_at(x+7,y+5,.45f,bg,"?");
        if(app.roll_jpg ? app.exports[index].marked : app.roll_decode.decode_selection[id])
            C2D_DrawRectSolid(x+17,y,.4f,7,7,C2D_Color32(88,194,99,255));
    }
    const char *hint = count ? "B: mark  SELECT: decode  Y: delete" : "No original photos";
    if (app.roll_jpg) {
        snprintf(line, sizeof line, "B: mark   Y: delete   %zu marked", app.marked_export_count);
        hint = count ? line : "No darkroom JPEGs";
    }
    text_at(12,184,.48f,fg,hint);
}
/* ROLL_DRAW_END */

static void draw(C3D_RenderTarget *top, C3D_RenderTarget *bottom)
{
    static const char *const pages[] = {"VIEW RAW15", "ROLL", "DARKROOM"};
    u32 bg = C2D_Color32(18, 22, 23, 255), fg = C2D_Color32(241, 235, 216, 255);
    u32 gold = C2D_Color32(248, 193, 107, 255), dim = C2D_Color32(40, 49, 48, 255);
    bool shutter_busy = app.save.thread != NULL;
    char line[100];
    C2D_TextBufClear(app.text);
    if (!C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) return;
    C2D_TargetClear(top, bg);
    C2D_SceneBegin(top);
    // PICA samples tiled row 0 at the top (v = 1).
    Tex3DS_SubTexture sub = {320, 240, 0, 1, 1, 1.0f - PREVIEW_TEX_ROWS / (float)PREVIEW_TEX_SIDE};
    float x = 40, y = 0;
    bool view = app.ui.page == FILM_VIEW && !app.probe_title;
    if (!view && app.image_width && app.image_height) {
        float scale = fminf(320.0f / app.image_width, 240.0f / app.image_height);
        sub.width = app.image_width * scale + .5f;
        sub.height = app.image_height * scale + .5f;
        unsigned tw,th;
        film_preview_texture_dims(app.image_width,app.image_height,&tw,&th);
        sub.right=tw/(float)PREVIEW_TEX_SIDE;
        sub.bottom=1-th/(float)PREVIEW_TEX_SIDE;
        x = (400 - sub.width) * .5f;
        y = (240 - sub.height) * .5f;
    }
    /* ROLL_EMPTY_IMAGE_BEGIN */
    if (app.ui.page!=FILM_ROLL || app.image_width) {
    C2D_DrawImageAt((C2D_Image){&app.texture, &sub}, x, y, 0, NULL, 1, 1);
    } else text_at(100,110,.65f,fg,"No photo preview");
    /* ROLL_EMPTY_IMAGE_END */
    draw_composition(x,y,sub.width,sub.height,gold);
    FilmRect crop;
    if (view && film_crop_rect(320, 240, app.ui.recipe.aspect, &crop) == FILM_OK) {
        u32 shade = C2D_Color32(0, 0, 0, 96);
        unsigned right = crop.x + crop.width, bottom_y = crop.y + crop.height;
        C2D_DrawRectSolid(40, 0, 0.1f, 320, crop.y, shade);
        C2D_DrawRectSolid(40, bottom_y, 0.1f, 320, 240 - bottom_y, shade);
        C2D_DrawRectSolid(40, crop.y, 0.1f, crop.x, crop.height, shade);
        C2D_DrawRectSolid(40 + right, crop.y, 0.1f, 320 - right, crop.height, shade);
        C2D_DrawRectSolid(40 + crop.x, crop.y, 0.2f, crop.width, 1, gold);
        C2D_DrawRectSolid(40 + crop.x, bottom_y - 1, 0.2f, crop.width, 1, gold);
        C2D_DrawRectSolid(40 + crop.x, crop.y, 0.2f, 1, crop.height, gold);
        C2D_DrawRectSolid(40 + right - 1, crop.y, 0.2f, 1, crop.height, gold);
    }

    if(view&&!shutter_busy&&app.live&&app.camera.exposure_mode==FILM_EXPOSURE_NATIVE_AE&&
       app.camera.ae_window_applied){
        /* Overlay only the successfully programmed CAMU AE window. Full
         * native VGA is scaled 1/2 to the displayed 320x240 viewport. */
        FilmAeRegion r=app.camera.ae_window;
        float left=40+r.x*.5f,top=r.y*.5f,w=r.width*.5f,h=r.height*.5f;
        u32 color=C2D_Color32(105,250,120,255);
        C2D_DrawRectSolid(left,top,.41f,w,2,color);
        C2D_DrawRectSolid(left,top+h-2,.41f,w,2,color);
        C2D_DrawRectSolid(left,top,.41f,2,h,color);
        C2D_DrawRectSolid(left+w-2,top,.41f,2,h,color);
    }
    if(app.debug.debug_mode)text_at(350,222,.45f,gold,"debug");
    C2D_TargetClear(bottom, bg);
    C2D_SceneBegin(bottom);
    if (shutter_busy) {
        text_at(12, 9, .82f, gold, pages[FILM_VIEW]);
        text_at(12, 34, .53f, fg, app.status);
        C3D_FrameEnd(0);
        return;
    }
    if (app.ui.page==FILM_DARKROOM && app.room.wb_editor) {
        draw_white_balance(bg,fg,gold);C3D_FrameEnd(0);return;
    }
    if (app.probe_title) {
        text_at(12, 9, 0.66f, gold, app.probe_title);
        for (unsigned i = 0; i < 6; ++i)
            text_at(12, 39 + i * 25, 0.48f, fg, app.probe_rows[i]);
        text_at(12, 205, 0.48f, gold, "B: back   ZL: CAM   ZR: native   SELECT+ZR: GPU");
        C3D_FrameEnd(0);
        return;
    }
    if (app.ui.page == FILM_VIEW) text_at(12, 9, 0.82f, gold, pages[app.ui.page]);
    else if (app.ui.page == FILM_DARKROOM) {
        for (unsigned tab = 0; tab < PRESET_COUNT; ++tab) {
            char label[] = {(char)('1' + tab), 0};
            draw_header_tab(HEADER_X + tab * PRESET_TAB_WIDTH, PRESET_TAB_WIDTH, label,
                            tab == app.darkroom_preset, bg, fg, gold, dim);
        }
    }
    if (view) {
        if (app.preview_failed) snprintf(line, sizeof line, "CAM ERROR");
        else if (!app.live) snprintf(line, sizeof line, "CAM OFF");
        else if (!app.preview_fps) snprintf(line, sizeof line, "%s %s WAIT", sensors[app.camera.sensor],
                                            "DMA");
        else snprintf(line, sizeof line, "%s %s %u FPS", sensors[app.camera.sensor],
                      "DMA", app.preview_fps);
        text_at(148, 12, 0.59f, gold, line);
        if (app.live) {
            FilmShutterReadiness readiness = film_camera_raw_shutter_readiness(
                "film-camera-shutter-raw/v1", &app.camera);
            const char *raw = readiness == FILM_SHUTTER_READY ? "RAW READY" :
                              readiness == FILM_SHUTTER_RETRYABLE ? "RAW RETRY  SELECT+L" :
                              readiness == FILM_SHUTTER_UNSUPPORTED ? "RAW UNSUPPORTED" :
                              readiness == FILM_SHUTTER_FAILED ? "RAW ERROR" : "RAW WAIT";
            text_at(12, 47, .40f, gold, raw);
        }
        if (app.camera.exposure.failed || (app.live && app.camera.exposure_mode == FILM_EXPOSURE_MANUAL)) {
            const char *state = app.camera.exposure.failed ? "ERROR" :
                                app.camera.exposure.ready ? "READY" : "SETTLING";
            if (app.manual_applied) snprintf(line, sizeof line, "Gain lock %s / Last %+d", state, app.applied_exposure);
            else snprintf(line, sizeof line, "Gain lock %s", state);
            text_at(170,45,.42f,gold,line);
        } else if (app.live && app.camera.ae_window_applied && app.camera.preview_ready) {
            snprintf(line, sizeof line, "Native %+d / %s", app.camera.native_ae_level, metering_names[app.metering]);
            text_at(195,45,.44f,gold,line);
        }
    }
    text_at(12, 34, 0.53f, fg, app.status);
    if (app.ui.page == FILM_VIEW && app.camera_controls) {
        C2D_DrawRectSolid(10,57,.1f,300,126,dim);
        text_at(18,61,.55f,gold,"CAMERA OPTIONS  /  D-PAD");
        for (unsigned i = 0; i < sizeof camera_options / sizeof *camera_options; ++i) {
            unsigned item = camera_options[i]; bool selected = app.control == item;
            float y = 82 + i * 23;
            if (selected) C2D_DrawRectSolid(13,y-2,.2f,294,22,C2D_Color32(75,82,64,255));
            text_at(19,y,.52f,selected?gold:fg,item == CAMERA_METERING ? "Metering" : control_names[item]);
            if (item == FILM_CAM_EXPOSURE_MODE)
                snprintf(line,sizeof line,"%s",app.camera_values[item] == FILM_EXPOSURE_MANUAL ? "Manual" : "Native AE");
            else if (item == CAMERA_METERING)
                snprintf(line,sizeof line,"%s",native_controls_ready() && app.camera.zoom == 1 ?
                    metering_names[app.metering] : "Unavailable");
            else if (item == FILM_CAM_EV_COMP && native_controls_ready())
                snprintf(line,sizeof line,"%+d",app.camera.native_ae_level);
            else if (item == FILM_CAM_EXPOSURE && app.live && app.camera.exposure_mode == FILM_EXPOSURE_MANUAL) {
                if (app.camera.exposure.failed) snprintf(line,sizeof line,"ERROR");
                else if (!app.camera.exposure.ready) snprintf(line,sizeof line,"SETTLING");
                else snprintf(line,sizeof line,"%+d",app.camera.exposure.step);
            } else snprintf(line,sizeof line,"Unavailable");
            text_at(206,y,.49f,selected?gold:fg,line);
        }
        text_at(17,178,.44f,gold,"^v SETTING    <> CHANGE    Y CLOSE");
    } else if (app.ui.page == FILM_VIEW) {
        C2D_DrawRectSolid(10,57,.1f,300,85,dim);
        bool native = app.camera_values[FILM_CAM_EXPOSURE_MODE] == FILM_EXPOSURE_NATIVE_AE;
        if(native&&app.live){
            bool locked=app.camera.ae_locked;
            C2D_DrawRectSolid(14,63,.2f,88,72,locked?gold:bg);
            text_at(24,82,.59f,locked?bg:gold,locked?"AE-L":"LOCK");
            text_at(25,107,.39f,locked?bg:fg,locked?"Release":"Tap AE");
            for(unsigned i=0;i<4;i++){
                int x=107+(i%2)*99,y=63+(i/2)*38;
                bool active=i==app.dr_mode;
                C2D_DrawRectSolid(x,y,.2f,96,34,active?gold:bg);
                text_at(x+13,y+7,.53f,active?bg:fg,dr_names[i]);
            }
        }else{
        text_at(19,65,.54f,fg,native?"NATIVE AE LEVEL":"MANUAL GAIN LOCK");
        snprintf(line,sizeof line,"%+d",app.camera_values[native?FILM_CAM_EV_COMP:FILM_CAM_EXPOSURE]);
        text_at(22,88,.94f,gold,line);
        text_at(97,104,.50f,fg,native?"LEFT/RIGHT   -5 .. +5":"LEFT/RIGHT   -3 .. +3");
        }
        snprintf(line,sizeof line,"METERING  %s",native_controls_ready() && app.camera.zoom == 1 ?
            metering_names[app.metering] : "Unavailable");
        text_at(18,147,.59f,gold,line);
        if (native) text_at(18,170,.46f,fg,"UP CENTER  DOWN GLOBAL  SEL+Y TOGGLE");
        snprintf(line,sizeof line,"A/R DNG  SEL+A SHOT  SEL+R GRAY  %ux",app.live?app.camera.zoom:1);
        text_at(15,190,.44f,fg,line);
    } else if (app.ui.page == FILM_ROLL) {
        draw_roll(bg,fg,gold,dim);
    } else draw_darkroom(bg, fg, gold, dim);
    for (unsigned i = 0; i < 3; ++i) {
        C2D_DrawRectSolid(i * 107, 204, 0.1f, 105, 36, i == app.ui.page ? gold : dim);
        text_at(i * 107 + 7, 213, 0.55f, i == app.ui.page ? bg : fg, pages[i]);
    }
    C3D_FrameEnd(0);
}

static void qa_rows(FILE *stream, const char *name)
{
    fprintf(stream, "SECTION %s\n", name);
    for (unsigned i = 0; i < 6; ++i)
        if (app.probe_rows[i][0]) fprintf(stream, "%s\n", app.probe_rows[i]);
    fflush(stream);
}

static void log_shutter_configuration(FILE *log)
{
    if (!log) return;
    bool new_model = false;
    Result model = APT_CheckNew3DS(&new_model);
    int model_code = -1;
    if (R_SUCCEEDED(cfguInit())) {
        u8 code;
        if (R_SUCCEEDED(CFGU_GetSystemModel(&code))) model_code = code;
        cfguExit();
    }
    s64 info, mhz = -1, l2 = -1;
    if (R_SUCCEEDED(model) && new_model && svcGetSystemInfo(&info, 0x20000, 0) == 1) {
        if (svcGetSystemInfo(&info, 0x10001, 0) == 0) mhz = info;
        if (svcGetSystemInfo(&info, 0x10001, 2) == 0) l2 = info;
    }
    fprintf(log, "SHUTTER_CONFIG model_code=%d new_model=%d kernel=%08" PRIx32
        " cpu_mhz=%" PRId64 " l2=%" PRId64 " worker_core=0\n",
        model_code, R_SUCCEEDED(model) ? (int)new_model : -1, osGetKernelVersion(), mhz, l2);
}

static void run_hardware_qa(const char *token, bool frames, C3D_RenderTarget *top, C3D_RenderTarget *bottom)
{
    FilmHardwareQA qa = {0};
    app.probe_title = "Remote hardware QA";
    snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "Connecting to upload host...");
    draw(top, bottom);
    if (!film_hardware_qa_open(&qa)) {
        snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "Host connection failed");
        return;
    }
    FILE *stream = qa.output;
    bool new_model = false;
    Result model = APT_CheckNew3DS(&new_model);
    s64 mhz = -1, l2 = -1, luma = -1, value = 0;
    if (svcGetSystemInfo(&value, 0x20000, 0) == 1) {
        if (svcGetSystemInfo(&value, 0x10000, 0) == 0) luma = value;
        if (new_model && svcGetSystemInfo(&value, 0x10001, 0) == 0) mhz = value;
        if (new_model && svcGetSystemInfo(&value, 0x10001, 2) == 0) l2 = value;
    }
    fprintf(stream, "F3QA1 %s\nSECTION system\n", token);
    fprintf(stream, "SYSTEM new_model=%d kernel=%08" PRIx32 " app_mem=%" PRIu32
            " app_free=%" PRIu32 " linear_free=%" PRIu32 " vram_free=%" PRIu32
            " cpu_mhz=%" PRId64 " l2=%" PRId64 " luma=%" PRId64 " wifi=%u\n",
            R_SUCCEEDED(model) ? (int)new_model : -1, osGetKernelVersion(),
            osGetMemRegionSize(MEMREGION_APPLICATION), osGetMemRegionFree(MEMREGION_APPLICATION),
            linearSpaceFree(), vramSpaceFree(), mhz, l2, luma, osGetWifiStrength());
    fflush(stream);
    camera_probe();
    qa_rows(stream, "camera_timing");
    fputs("SECTION camera_color\n", stream);
    fflush(stream);
    film_hardware_qa_camera(stream, frames);
    for (FilmSensor sensor = FILM_CAMERA_REAR1; sensor <= FILM_CAMERA_FRONT && !ferror(stream); ++sensor) {
        static const char *const sections[] = {"native_rear1", "native_rear2", "native_front"};
        native_camera_probe(sensor);
        qa_rows(stream, sections[sensor - FILM_CAMERA_REAR1]);
    }
    if (!ferror(stream)) {
        acceleration_probe();
        qa_rows(stream, "cpu_lut_and_gpu_tile");
        develop_quality_probe();
        qa_rows(stream, "gpu_full_resize");
        layer_quality_probe();
        qa_rows(stream, "gpu_three_layers");
    }
    fputs("DONE\n", stream);
    bool sent = film_hardware_qa_confirm(&qa);
    film_hardware_qa_close(&qa);
    app.probe_title = "Remote hardware QA";
    memset(app.probe_rows, 0, sizeof app.probe_rows);
    snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "%s", sent ? "Report sent to host" : "Report interrupted");
}

#ifdef FILM_AE_PROBE
#include "ae_probe.h"
static C3D_RenderTarget *ae_bottom,*ae_top;
static bool ae_guiding;
static bool ae_exit;

static void ae_panel(const char *name,const char *message,const char *action,float progress)
{
    u32 bg=C2D_Color32(18,22,23,255),fg=C2D_Color32(241,235,216,255),gold=C2D_Color32(248,193,107,255);
    C2D_TextBufClear(app.text);
    if(!C3D_FrameBegin(C3D_FRAME_SYNCDRAW))return;
    if(ae_guiding){
        C2D_TargetClear(ae_top,bg);
        C2D_SceneBegin(ae_top);
        const Tex3DS_SubTexture sub={320,240,0,1,1,1.0f-PREVIEW_TEX_ROWS/(float)PREVIEW_TEX_SIDE};
        C2D_DrawImageAt((C2D_Image){&app.texture,&sub},40,0,0,NULL,1,1);
    }
    C2D_TargetClear(ae_bottom,bg);
    C2D_SceneBegin(ae_bottom);
    text_at(14,10,.62f,gold,"DEBUG   /   AE LAB");
    text_at(14,49,ae_guiding?.52f:.65f,fg,name);
    text_at(14,86,.49f,gold,message);
    C2D_DrawRectSolid(14,123,0,292,4,C2D_Color32(56,65,64,255));
    if(progress>0)C2D_DrawRectSolid(14,123,0,292*progress,4,gold);
    text_at(14,150,.45f,fg,"SD   /3ds/Film3DS/debug/AE/");
    text_at(14,199,.48f,fg,action);
    C3D_FrameEnd(0);
}

static bool ae_screen(const char *stage,const char *msg,unsigned i,unsigned n,bool wait)
{
    char line[80];
    if(n)snprintf(line,sizeof line,"%s    %u / %u",stage,i,n);
    else snprintf(line,sizeof line,"%s",stage);
    do {
        if(!aptMainLoop()){ae_exit=true;return false;}
        hidScanInput();
        u32 keys=hidKeysDown();
        if(keys&KEY_START)ae_exit=true;
        if(ae_exit||(keys&KEY_B))return false;
        ae_panel(line,msg,wait?"A  Continue      B  Stop":"B  Stop and restore",n?(float)i/n:0);
        if(!wait||(keys&KEY_A))return true;
    }while(true);
}

static int final_guide(const FilmImage *im,const char *prompt,unsigned y,float high)
{
    if(!aptMainLoop()){ae_exit=true;return -1;}
    hidScanInput();
    u32 keys=hidKeysDown();
    if(keys&KEY_START)ae_exit=true;
    if(ae_exit||(keys&KEY_B))return -1;
    char info[64];
    snprintf(info,sizeof info,"Y %u   /   highlights %.2f%%",y,high*100);
    show_camera_image(im,FILM_601_FULL,0);
    ae_guiding=true;
    const char *hint=strstr(prompt,"Cover")&&y>40?"Darker please   /   A confirm":
        strstr(prompt,"Bright")&&high<.003f?"Aim at brighter sky   /   A confirm":"A  Confirm view       B  Stop";
    ae_panel(prompt,info,hint,y/255.f);
    ae_guiding=false;
    return (keys&KEY_A)?1:0;
}

static bool ae_menu(C3D_RenderTarget *top,C3D_RenderTarget *bottom)
{
    static const char *names[]={"Final   AE-L + DR","AE-L   Light test","All   A B C D F","A   Native AE","B   CAMU / MCU","C   AE limits","D   Manual + RAW","F   Dynamic range","I   ISP native pairs"};
    ae_top=top;ae_bottom=bottom;
    unsigned index=0;
    char result[80]="Rear 1    /    15 fps    /    Local only";
    while(aptMainLoop()){
        hidScanInput();
        u32 keys=hidKeysDown();
        if(keys&KEY_START)return false;
        if(keys&KEY_B)return true;
        if(keys&KEY_LEFT)index=(index+8)%9;
        if(keys&KEY_RIGHT)index=(index+1)%9;
        if(keys&KEY_A){
            if(app.camera.initialized)strcpy(result,"B  Return and press L to close camera");
            else {
                AeResult status=film_ae_run("PL*ABCDFI"[index],ae_screen,final_guide,result);
                if(ae_exit)return false;
                if(status==AE_UNSAFE){
                    while(aptMainLoop()){
                        ae_panel("Restore unverified",result,"START  Exit / restart device",0);
                        hidScanInput();
                        if(hidKeysDown()&KEY_START)break;
                    }
                    return false;
                }
            }
        }
        ae_panel(names[index],result,"< >  Group      A  Run      B  Back",0);
    }
    return false;
}
#endif

int main(int argc, char **argv)
{
    const char *qa_token = NULL;
    const char *raw_qa_token = NULL;
    const char *raw_recover_token = NULL;
    bool raw_recover_only=false;
    bool qa_frames = false;
    for (int i = 1; i < argc; ++i) {
        /* Retired chart-probe launches must not open the camera. */
        if (!strcmp(argv[i],"f3scene-gray") || !strncmp(argv[i],"f3sceneqa=",10)) return 1;
        if (!strncmp(argv[i], "f3qa=", 5) && strlen(argv[i] + 5) == 32 &&
            strspn(argv[i] + 5, "0123456789abcdef") == 32) qa_token = argv[i] + 5;
        if (!strcmp(argv[i], "f3qa-frames")) qa_frames = true;
        if (!strncmp(argv[i],"f3rawqa=",8)&&film_raw_qa_token_valid(argv[i]+8))raw_qa_token=argv[i]+8;
        if (!strncmp(argv[i],"f3rawrecover=",13)&&film_raw_qa_token_valid(argv[i]+13))raw_recover_token=argv[i]+13;
        if (!strcmp(argv[i],"f3rawrecover-only"))raw_recover_only=true;
    }
    gfxInitDefault();
    bool c3d = C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    bool c2d = c3d && C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    if (!c2d) { if (c3d) C3D_Fini(); gfxExit(); return 1; }
    C2D_Prepare();
    C3D_RenderTarget *top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    C3D_RenderTarget *bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    app.text = C2D_TextBufNew(1024);
    bool texture = C3D_TexInit(&app.texture, PREVIEW_TEX_SIDE, PREVIEW_TEX_SIDE, GPU_RGB8);
    if (!top || !bottom || !app.text || !texture) goto cleanup;
    C3D_TexSetFilter(&app.texture, GPU_NEAREST, GPU_NEAREST);
    for (unsigned i = 0; i < ROLL_VISIBLE_TEXTURES; ++i) {
        RollThumbnail *thumbnail = &app.thumbnails[i];
        thumbnail->allocated = C3D_TexInit(&thumbnail->texture, ROLL_TEX_SIDE, ROLL_TEX_SIDE, GPU_RGB8);
        if (thumbnail->allocated) C3D_TexSetFilter(&thumbnail->texture, GPU_LINEAR, GPU_LINEAR);
    }
    memset(app.texture.data, 0, PREVIEW_TEX_SIDE * PREVIEW_TEX_SIDE * 3);
    mkdir("sdmc:/3ds", 0777);
    mkdir(ROOT, 0777);
    mkdir(LOGS,0777);
    mkdir(ROLLS, 0777);
    mkdir(EXPORTS, 0777);
    mkdir(PREVIEWS,0777);
    mkdir(LUTS, 0777);
    mkdir(RAWS,0777);
    if(raw_qa_token) {
        app.probe_title="RAW capture automation";
        snprintf(app.probe_rows[0],sizeof app.probe_rows[0],"Production capture; returning evidence...");
        draw(top,bottom);
        bool reported=film_raw_capture_qa(raw_qa_token,raw_recover_token,raw_recover_only);
        snprintf(app.probe_rows[0],sizeof app.probe_rows[0],"%s",reported?"Report delivered; inspect host result":"Report failed; SD trace retained");
        snprintf(app.probe_rows[1],sizeof app.probe_rows[1],"START: exit to Homebrew Launcher");
        while(aptMainLoop()){hidScanInput();if(hidKeysDown()&KEY_START)break;draw(top,bottom);}
        goto cleanup;
    }
    app.log=fopen(LOGS "film3ds.log","a");
    app.camera.runtime_log=app.log;
    if(app.log){setvbuf(app.log,NULL,_IOLBF,0);fprintf(app.log,"APP startup ms=%llu\n",(unsigned long long)osGetTime());fflush(app.log);}
    bool romfs_mounted = R_SUCCEEDED(romfsInit());
    if (romfs_mounted) {
        unsigned installed=0;FilmStatus installed_status=film_lut_install_missing("film-lut-install/v1",PACKED_LUTS,LUTS,&installed);
        film_log(app.log,"film-lut-install/v1",installed_status,installed);
        for (unsigned i = 0; i < FILM_GRAIN_COUNT; ++i) {
            struct stat profile;
            app.grain_reference[i] = stat(grain_paths[i], &profile) == 0 && S_ISREG(profile.st_mode);
        }
    }
    scan_looks(LUTS);
    load_roll();
    app.settings = film_darkroom_preset_default();
    for (unsigned tab = 0; tab < PRESET_COUNT; ++tab) {
        app.presets[tab] = app.settings;
        if (!tab) continue;
        app.preset_status[tab] = film_darkroom_preset_read(preset_paths[tab], &app.presets[tab]);
        FilmDarkroomPreset *p=&app.presets[tab];
        if(app.preset_status[tab]==FILM_OK)
            app.preset_status[tab]=film_bake_scene_curve(&app.curves[tab],p->raw_shadows,p->raw_midtones,p->raw_highlights);
        if (app.preset_status[tab] != FILM_OK)
            film_log(app.log, "Darkroom preset read", app.preset_status[tab], tab + 1);
    }
    app.ae_region=film_ae_region_default();
    app.control=FILM_CAM_EXPOSURE_MODE;
    FILE *atlas=fopen("romfs:/grain/pan400.f3gt","rb");
    if(atlas){FilmStatus gs=film_grain_texture_load(atlas,&app.grain_texture);fclose(atlas);film_log(app.log,"Grain texture",gs,0);}
    if (!qa_token) run_commands();
    bool calibration_logged=false;
    show_camera_closed();
    update_status("L: camera  Y: settings  X: pages", FILM_OK, 0);
    if (qa_token) run_hardware_qa(qa_token, qa_frames, top, bottom);

    log_shutter_configuration(app.log);
    while (aptMainLoop()) {
        FilmPage previous_page = app.ui.page;
        unsigned previous_photo = app.ui.selection;
        FilmAspect previous_aspect = app.ui.recipe.aspect;
        bool saved = finish_capture(false);
        hidScanInput();
        uint64_t scan_tick = shutter_ticks();
        u32 keys = hidKeysDown();
        if(keys){
            unsigned key=keys==KEY_A?FILM_DEBUG_A:keys==KEY_B?FILM_DEBUG_B:
                (keys&KEY_UP)&&!(keys&~KEY_UP)?FILM_DEBUG_UP:(keys&KEY_DOWN)&&!(keys&~KEY_DOWN)?FILM_DEBUG_DOWN:FILM_DEBUG_OTHER;
            bool was_debug=app.debug.debug_mode;
            if(film_debug_mode_key(&app.debug,key)){
                atomic_store(&app.camera.debug_mode,app.debug.debug_mode);
                if(app.log){fprintf(app.log,"DEBUG %s ms=%llu\n",app.debug.debug_mode?"ON":"OFF",(unsigned long long)osGetTime());fflush(app.log);}
            }
            if((was_debug||app.debug.debug_mode)&&app.log){fprintf(app.log,"KEY ms=%llu down=%08lx held=%08lx page=%u\n",
                (unsigned long long)osGetTime(),(unsigned long)keys,(unsigned long)hidKeysHeld(),app.ui.page);fflush(app.log);}
        }
        if (app.save.thread) {
            if (keys & KEY_START) break;
            unsigned phase = atomic_load(&app.camera.shutter_phase);
            if (phase == FILM_SHUTTER_ACQUIRING) {
                static const char *const names[] = {"Manual/AE verify", "RAW preconditions", "Lock AE/AWB",
                    "Native gate", "RAW switch", "RAW settle", "RAW retain", "Camera restore"};
                unsigned step = atomic_load(&app.camera.capture_phase);
                snprintf(app.status, sizeof app.status, "%s #%04u", step < 8 ? names[step] : "RAW capture", app.save.id);
            } else snprintf(app.status, sizeof app.status, "Saving DNG #%04u", app.save.id);
            draw(top, bottom);
            continue;
        }

        if(app.roll_decode.decode_active){
            if(keys&KEY_START)break;
            if(keys&KEY_B){film_roll_decode_cancel(&app.roll_decode);update_status("Decode stopped",FILM_OK,0);}
            else{
                snprintf(app.status,sizeof app.status,"Decode %u/%u #%04u; B stops",
                    app.roll_decode.decode_position+1,app.roll_decode.decode_count,
                    app.roll_decode.decode_ids[app.roll_decode.decode_position]);
                draw(top,bottom);decode_roll_step();
            }
            roll_prepare_grid();draw(top,bottom);continue;
        }
        if (app.ui.page == FILM_DARKROOM && app.preset_confirm) {
            if (keys) confirm_darkroom_preset(film_darkroom_preset_confirm_right(keys, KEY_RIGHT));
            draw(top, bottom);
            continue;
        }
        if(keys==KEY_B&&app.ui.page==FILM_ROLL&&!app.roll_jpg&&!app.roll.deleting&&app.count){
            film_roll_decode_toggle(&app.roll_decode,app.photos[app.ui.selection]);
            draw(top,bottom);continue;
        }
        /* ROLL_MODAL_INPUT_BEGIN */
        if (app.ui.page == FILM_ROLL && app.roll_jpg && app.export_delete_count) {
            jpeg_delete_input(keys);draw(top,bottom);continue;
        }
        if (app.ui.page==FILM_ROLL && app.roll.deleting) {
            roll_delete_input(keys);draw(top,bottom);continue;
        }
        if (keys == KEY_B && app.ui.page == FILM_ROLL && app.roll_jpg && app.export_count && !app.probe_title) {
            mark_jpeg();draw(top,bottom);continue;
        }
        /* ROLL_MODAL_INPUT_END */
        /* DARKROOM_PREVIEW_INPUT_BEGIN */
        u32 held=hidKeysHeld(),repeated=hidKeysDownRepeat();
        bool roll_preset_cycled = app.ui.page == FILM_ROLL && !app.roll_jpg && (keys & KEY_ZR);
        if (roll_preset_cycled) {
            app.roll_preset = (app.roll_preset + 1) % PRESET_COUNT;
            keys &= ~KEY_ZR;
        }
        if (app.ui.page == FILM_VIEW && (held & KEY_SELECT) && (keys & KEY_Y)) {
            select_metering(app.metering == FILM_AE_GLOBAL ? FILM_AE_CENTER : FILM_AE_GLOBAL);
            keys &= ~KEY_Y;
        }
        if (app.ui.page==FILM_DARKROOM && app.room.wb_editor) {
            if (keys || repeated) {
                white_balance_input(keys,repeated);
                draw(top,bottom);
            } else gspWaitForVBlank();
            continue;
        }
#ifdef FILM_AE_PROBE
        if(app.ui.page==FILM_DARKROOM && (keys==KEY_Y || keys==(KEY_Y|KEY_SELECT)) &&
           app.room.row==DARKROOM_GRAIN_BACKEND && !app.probe_title && !app.save.thread) {
            if(held&KEY_SELECT)full_replay("film-full-replay/v1",top,bottom);
            else pica_probe("film-pica-suite/v1",top,bottom);
            draw(top,bottom);continue;
        }
#endif
        if (app.ui.page==FILM_DARKROOM && keys==KEY_SELECT && !app.probe_title) {
            save_darkroom_preview();draw(top,bottom);continue;
        }
        if (app.room.preview.pixels && (keys&(KEY_X|KEY_L|KEY_R|KEY_START|KEY_ZL|KEY_ZR)))
            film_darkroom_discard(&app.room);
        /* DARKROOM_PREVIEW_INPUT_END */
        if(keys==KEY_SELECT && app.ui.page==FILM_ROLL && !app.roll_jpg) {
            if(app.count)prepare_selected_preview();else import_raw_on_device();
            draw(top,bottom);continue;
        }
        if(app.ui.page==FILM_ROLL&&!app.roll_jpg&&(keys&KEY_Y)&&(held&KEY_SELECT)) {
            import_raw_on_device();draw(top,bottom);continue;
        }
        if((keys&KEY_START)&&(held&KEY_SELECT)&&(app.ui.page==FILM_VIEW||app.ui.page==FILM_ROLL)){
            serve_selected_evidence(top,bottom);continue;
        }
        if (keys & KEY_START) break;
        if(keys==KEY_ZL&&app.ui.page==FILM_VIEW&&native_controls_ready()&&!app.probe_title){
            set_view_exposure(-1);
            keys=0;
        }
        if (keys & KEY_ZL) {
            if (app.ui.page == FILM_DARKROOM && (hidKeysHeld() & KEY_SELECT) && !app.save.thread) {
                app.probe_title = "Develop quality";
                memset(app.probe_rows, 0, sizeof app.probe_rows);
                snprintf(app.probe_rows[0], sizeof app.probe_rows[0], "Testing both export sizes...");
                draw(top, bottom);
                develop_quality_probe();
            } else if (app.ui.page == FILM_DARKROOM && !app.probe_title && !(hidKeysHeld() & KEY_SELECT)) {
                film_darkroom_select(&app.room, DARKROOM_ASPECT);
            } else if (app.ui.page != FILM_DARKROOM) camera_probe();
        }
        if (keys & KEY_ZR) {
            if ((hidKeysHeld() & KEY_SELECT) && app.ui.page == FILM_DARKROOM) layer_quality_probe();
            else if (hidKeysHeld() & KEY_SELECT) acceleration_probe();
            else if (app.ui.page == FILM_DARKROOM && !app.probe_title) app.settings.halation = !app.settings.halation;
            else native_camera_probe(app.live ? app.camera.sensor : FILM_CAMERA_REAR1);
        }
        if (keys & KEY_B) app.probe_title = NULL;
        if (app.probe_title) {
            draw(top, bottom);
            continue;
        }
        if ((keys & KEY_L) && (held & KEY_SELECT) && app.ui.page == FILM_VIEW) {
            FilmStatus status = film_camera_request_raw_reprepare(&app.camera);
            if (status == FILM_OK) {
                film_log(app.log, "film-camera-raw-reprepare/v1", status, app.camera.raw_epoch);
                snprintf(app.status, sizeof app.status, "Waiting for RAW preview");
            } else snprintf(app.status, sizeof app.status, "No retryable RAW preparation");
            keys &= ~KEY_L;
        }
        if (keys & KEY_L) {
            app.dr_mode=0;app.preview_highlights=0;
            FilmSensor next = app.live ? FILM_CAMERA_FRONT + 1 : FILM_CAMERA_REAR1;
            film_camera_close(&app.camera);
            reset_preview_tracking();
            app.preview_failed = false;
            if (next > FILM_CAMERA_FRONT) {
                app.live = false;
                show_camera_closed();
                update_status("Camera closed; L opens RAW",FILM_OK,0);
            } else {
                FilmStatus status = film_camera_open(&app.camera, FILM_YUYV, next);
                app.live = status == FILM_OK;
                app.preview_failed = !app.live;
                update_status("CAM init", status, app.camera.last_result);
                if (status == FILM_OK) {
                    status = film_camera_request_15fps(&app.camera);
                    app.live = status == FILM_OK;
                    app.preview_failed = !app.live;
                    film_log(app.log, "film-camera-native-preview/v1 15fps", status, app.camera.last_result);
                    if (status != FILM_OK) {
                        update_status("Native camera 15fps", status, app.camera.last_result);
                        film_camera_close(&app.camera);
                    }
                }
                if (app.live) {
                    app.camera_yuv = FILM_601_FULL;
                    FilmStatus matrix = film_camera_yuv_matrix(&app.camera, &app.camera_yuv);
                    film_log(app.log, "CAM color matrix", matrix, app.camera.last_result);
                    if (!calibration_logged) {
                        film_camera_log_calibration(app.log);
                        calibration_logged = true;
                    }
                    app.camera_auto = film_camera_auto_state(&app.camera);
                    if(app.camera.sensor!=FILM_CAMERA_REAR1 &&
                       app.camera_values[FILM_CAM_EXPOSURE_MODE]==FILM_EXPOSURE_MANUAL) {
                        app.camera_values[FILM_CAM_EXPOSURE_MODE]=FILM_EXPOSURE_NATIVE_AE;
                        update_status("Lens supports Native AE only",FILM_OK,0);
                    }
                    FilmStatus exposure = film_camera_select_exposure_mode(&app.camera,
                        (FilmExposureMode)app.camera_values[FILM_CAM_EXPOSURE_MODE],
                        app.camera_values[FILM_CAM_EV_COMP], app.ae_region, app.log);
                    if(exposure!=FILM_OK){update_status("Exposure mode/AE window",exposure,app.camera.last_result);film_camera_close(&app.camera);}
                    else app.camera_auto=film_camera_auto_state(&app.camera);
                    if (!app.camera.initialized) {
                        app.live = false;
                        app.preview_failed = true;
                    }
                }
            }
        }
        if ((keys & KEY_Y) && (hidKeysHeld() & KEY_SELECT)) y2r_check();
        else if ((keys & KEY_Y) && app.ui.page == FILM_VIEW) app.camera_controls = !app.camera_controls;
        if (keys & KEY_X) film_ui_key(&app.ui, UI_NEXT_PAGE);
        if ((keys & KEY_B) && app.ui.page != FILM_DARKROOM) {
            if (app.ui.page == FILM_VIEW && app.camera_controls) app.camera_controls = false;
            else film_ui_key(&app.ui, UI_BACK);
        }
        sync_darkroom();
        if (app.ui.page == FILM_VIEW && app.camera_controls && !(held & KEY_SELECT)) {
            unsigned count = sizeof camera_options / sizeof *camera_options;
            unsigned row = 0;
            while (row + 1 < count && camera_options[row] != app.control) ++row;
            int vertical = (!!(keys & KEY_DDOWN)) - (!!(keys & KEY_DUP));
            int horizontal = (!!(keys & KEY_DRIGHT)) - (!!(keys & KEY_DLEFT));
            if (vertical) app.control = camera_options[(row + count + vertical) % count];
            else if (horizontal) adjust_camera(horizontal);
        } else if (app.ui.page == FILM_VIEW && !(held & KEY_SELECT)) {
            int zoom_change = (!!(keys & KEY_CPAD_UP)) - (!!(keys & KEY_CPAD_DOWN));
            int horizontal = (!!(keys & KEY_DRIGHT)) - (!!(keys & KEY_DLEFT));
            int vertical = (!!(keys & KEY_DUP)) - (!!(keys & KEY_DDOWN));
            if (zoom_change && app.live) {
                unsigned target = zoom_change > 0 ? 2 : 1;
                if (target != app.camera.zoom) {
                    FilmStatus status = film_camera_set_zoom(&app.camera, target);
                    app.live = app.camera.initialized;
                    app.preview_failed = !app.live;
                    reset_preview_tracking();
                    update_status(target == 2 ? "CAM zoom 2x" : "CAM zoom 1x", status, app.camera.last_result);
                }
            } else if (horizontal) {
                app.control = app.camera_values[FILM_CAM_EXPOSURE_MODE] == FILM_EXPOSURE_NATIVE_AE ?
                    FILM_CAM_EV_COMP : FILM_CAM_EXPOSURE;
                adjust_camera(horizontal);
            } else if (vertical) {
                select_metering(film_ae_metering_step(app.metering, vertical));
            }
        } else if (app.ui.page == FILM_DARKROOM) {
            /* DARKROOM_CONTROLS_BEGIN */
            if (held&KEY_B) {
                int dx=((repeated&KEY_DRIGHT)!=0)-((repeated&KEY_DLEFT)!=0);
                int dy=((repeated&KEY_DDOWN)!=0)-((repeated&KEY_DUP)!=0);
                bool circle=dx==0 && dy==0;
                if (circle) {
                    dx=((repeated&KEY_CPAD_RIGHT)!=0)-((repeated&KEY_CPAD_LEFT)!=0);
                    dy=((repeated&KEY_CPAD_DOWN)!=0)-((repeated&KEY_CPAD_UP)!=0);
                }
                if (dx || dy) {
                    film_darkroom_pan(&app.settings.recipe,app.source_width,app.source_height,dx,dy,circle);
                    film_darkroom_update_geometry(&app.room,&app.settings.recipe);
                }
            } else {
                if (keys & KEY_UP) film_darkroom_move(&app.room, -1);
                if (keys & KEY_DOWN) film_darkroom_move(&app.room, 1);
                if (keys & KEY_LEFT) adjust_darkroom(-1);
                if (keys & KEY_RIGHT) adjust_darkroom(1);
                if ((keys&KEY_Y) && !(held&KEY_SELECT) && app.room.row==DARKROOM_WB) {
                    app.settings.recipe.white_balance.kelvin=0;film_darkroom_discard(&app.room);
                }
            }
            /* DARKROOM_CONTROLS_END */
        } else {
            /* ROLL_CONTROLS_BEGIN */
            if (app.ui.page == FILM_ROLL) {
                int dx=((keys&KEY_RIGHT)!=0)-((keys&KEY_LEFT)!=0);
                int dy=dx ? 0 : ((repeated&KEY_DOWN)!=0)-((repeated&KEY_UP)!=0);
                if (app.roll_jpg) {
                    select_jpeg(film_roll_grid_move(app.export_selection, app.export_count, dx, dy));
                } else film_roll_move(&app.roll,&app.ui,dx,dy);
                if ((keys & KEY_Y) && app.roll_jpg && !(held & KEY_SELECT)) {
                    if (app.export_count) {
                        app.export_delete_count = app.marked_export_count ? app.marked_export_count : 1;
                        keys &= ~(KEY_A | KEY_TOUCH | KEY_R);
                    }
                } else if ((keys&KEY_Y) && !app.roll_jpg) {
                    FilmStatus status=app.save.thread?FILM_STATE:
                        film_roll_request_delete(&app.roll,&app.ui,app.photos,app.count);
                    if (status!=FILM_OK) update_status("Delete original",status,0);
                    else keys&=~(KEY_A|KEY_TOUCH|KEY_R);
                }
            }
            /* ROLL_CONTROLS_END */
        }
        FilmPage page_before_action = app.ui.page;
        FilmAction action = UI_NONE;
        if ((keys & KEY_A) && !(app.ui.page == FILM_ROLL && app.roll_jpg))
            action = film_ui_key(&app.ui, UI_ACCEPT);
        if (keys & KEY_TOUCH) {
            touchPosition touch;
            hidTouchRead(&touch);
#ifdef FILM_AE_PROBE
            if(app.ui.page==FILM_VIEW && !app.save.thread &&
               ((touch.px>=10 && touch.px<150 && touch.py>=5 && touch.py<36) ||
                (touch.px<107 && touch.py>=204))){
                if(!ae_menu(top,bottom))break;
                if(!app.live)show_camera_closed();
                draw(top,bottom);
                continue;
            }
#endif
            if(app.ui.page==FILM_VIEW&&!app.camera_controls&&native_controls_ready()&&
               touch.py>=63&&touch.py<135&&touch.px>=14&&touch.px<302){
                int x=touch.px,y=touch.py;
                if(x<102)set_view_exposure(-1);
                else if(x>=107&&(x-107)%99<96&&(y-63)%38<34)
                    set_view_exposure((x-107)/99+2*((y-63)/38));
                keys&=~(KEY_A|KEY_R);
                action=UI_NONE;
            }
            /* ROLL_TOUCH_BEGIN */
            if (app.ui.page==FILM_ROLL && touch.py<204) {
                if (touch.py >= HEADER_Y && touch.py < HEADER_Y + HEADER_HEIGHT) {
                    if (touch.px >= HEADER_X && touch.px < HEADER_X + 2 * ROLL_TAB_WIDTH)
                        select_roll_tab(touch.px >= HEADER_X + ROLL_TAB_WIDTH);
                    else if (!app.roll_jpg && touch.px >= ROLL_ID_X && touch.px < ROLL_ID_X + ROLL_TAB_WIDTH && !roll_preset_cycled)
                        app.roll_preset = (app.roll_preset + 1) % PRESET_COUNT;
                } else if (app.roll_jpg) {
                    size_t selection;
                    if (film_roll_grid_touch(app.export_first, app.export_count, touch.px, touch.py, &selection))
                        select_jpeg(selection);
                } else film_roll_touch(&app.roll,&app.ui,touch.px,touch.py);
            } else
            /* ROLL_TOUCH_END */
            if (app.ui.page == FILM_DARKROOM && touch.py >= HEADER_Y && touch.py < HEADER_Y + HEADER_HEIGHT &&
                touch.px >= HEADER_X && touch.px < HEADER_X + PRESET_COUNT * PRESET_TAB_WIDTH) {
                select_darkroom_preset((touch.px - HEADER_X) / PRESET_TAB_WIDTH);
            } else if (app.ui.page == FILM_DARKROOM && touch.py >= FILM_DARKROOM_ROW_Y &&
                touch.py < FILM_DARKROOM_ROW_Y + FILM_DARKROOM_VISIBLE_ROWS * FILM_DARKROOM_ROW_HEIGHT) {
                unsigned row = app.room.first_row + (touch.py - FILM_DARKROOM_ROW_Y) / FILM_DARKROOM_ROW_HEIGHT;
                if (row < DARKROOM_ROW_COUNT) {
                    bool selected = app.room.row == (FilmDarkroomRow)row;
                    film_darkroom_select(&app.room, (FilmDarkroomRow)row);
                    if (selected && row != DARKROOM_SAVE_PRESET && touch.px >= 133)
                        adjust_darkroom(touch.px < 222 ? -1 : 1);
                }
            } else if (app.ui.page == FILM_DARKROOM && touch.py < 204) {
                if (touch.py >= 181) action = UI_EXPORT;
            } else if (app.ui.page == FILM_VIEW && !app.camera_controls && touch.py < 154) {
                /* Output controls live in darkroom; tapping here does not edit them. */
            } else if (!app.camera_controls || app.ui.page != FILM_VIEW || touch.py >= 154)
                action = film_ui_touch(&app.ui, touch.px, touch.py);
        }
        if (app.ui.page != page_before_action) sync_darkroom();
        bool capture_requested = app.ui.page == FILM_VIEW && (action == UI_CAPTURE || (keys & KEY_R));
        bool capture_started = capture_requested &&
            capture_photo(film_camera_shutter_intent((held & KEY_SELECT) != 0,
                (keys & KEY_A) != 0, (keys & KEY_R) != 0), scan_tick);
        bool camera_failed = false;
        if (app.live && app.ui.page == FILM_VIEW && !capture_started) {
            if (app.ui.recipe.aspect != previous_aspect) reset_exposure_tracking();
            FilmStatus status = update_preview();
            if (status != FILM_OK) {
                update_status("CAM preview", status, app.camera.last_result);
                snprintf(app.status, sizeof app.status, "CAM %s %s %08lX",
                         app.camera.preview_stage ? app.camera.preview_stage : "preview",
                         film_status_name(status), (unsigned long)app.camera.last_result);
                film_camera_close(&app.camera);
                app.live = false;
                app.preview_failed = true;
                camera_failed = true;
            }
        } else if (app.live && app.ui.page != FILM_VIEW && previous_page == FILM_VIEW) {
            FilmStatus status = film_camera_preview_stop(&app.camera);
            reset_preview_tracking();
            if (status != FILM_OK) {
                update_status("CAM stop", status, app.camera.last_result);
                app.live = false;
                app.preview_failed = true;
                camera_failed = true;
            }
        }
        if (!camera_failed && action == UI_EXPORT && !app.save.thread) {
            snprintf(app.status, sizeof app.status, "%s",
                     app.settings.recipe.lut_id[0] && app.settings.recipe.profile.strength > 0 ? "Applying LUT..." : "Developing...");
            draw(top, bottom);
            preview_darkroom(false);
        }
        /* ROLL_REFRESH_BEGIN */
        if (app.ui.page == FILM_ROLL && app.roll_jpg && previous_page != FILM_ROLL) {
            refresh_jpeg_catalog();
        } else if ((saved || app.ui.page!=previous_page || app.ui.selection!=previous_photo) && app.ui.page!=FILM_VIEW) {
            roll_show_selection();
        }
        else if (app.ui.page==FILM_VIEW && previous_page!=FILM_VIEW && !app.live) {
            show_camera_closed();
        }
        /* ROLL_REFRESH_END */
        bool grid_changed=roll_prepare_grid();
        if(app.ui.page!=FILM_VIEW&&!keys&&!repeated&&!saved&&!app.save.thread&&
           !grid_changed&&app.ui.page==previous_page&&app.ui.selection==previous_photo)
            continue;
        draw(top, bottom);
    }
    film_raw_scene_free(&app.decoded_scene);
    free(app.exports);
    film_darkroom_discard(&app.room);
    finish_capture(true);
    film_camera_close(&app.camera);
    film_lut_free(&app.preview_lut);
    free(app.luts);app.luts=NULL;
    film_grain_texture_free(&app.grain_texture);
    if (romfs_mounted) romfsExit();
    if (app.log) fclose(app.log);
cleanup:
    film_3ds_develop_release();
    /* Shutdown must not depend on another VBlank after an APT close.
     * C3D_Fini drains submitted GPU work before its resources are freed. */
    C3D_Fini();
    if (texture) C3D_TexDelete(&app.texture);
    for (unsigned i = 0; i < ROLL_VISIBLE_TEXTURES; ++i)
        if (app.thumbnails[i].allocated) C3D_TexDelete(&app.thumbnails[i].texture);
    if (app.text) C2D_TextBufDelete(app.text);
    C2D_Fini();
    gfxExit();
    return top && bottom && texture && app.text ? 0 : 1;
}
