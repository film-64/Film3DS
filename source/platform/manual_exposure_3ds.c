#include "platform_camera.h"
#include <3ds.h>
#include <string.h>

#ifndef FILM_CAMERA_VERBOSE
#define FILM_CAMERA_VERBOSE 0
#endif

enum { WIDTH = 640, HEIGHT = 480, CAMERA_BYTES = WIDTH * HEIGHT * 2 };

static int32_t register_open(void *context, const char *service, uint32_t *handle)
{
    (void)context;
    return srvGetServiceHandle(handle, service);
}
static int32_t register_exchange(void *context, uint32_t handle,
                                 const uint32_t request[4], uint32_t reply[3])
{
    (void)context;
    u32 *buffer = getThreadCommandBuffer();
    memset(buffer, 0, 64 * sizeof *buffer);
    memcpy(buffer, request, 4 * sizeof *request);
    Result rc = svcSendSyncRequest(handle);
    /* Copy before clocks, filesystem or other services reuse this buffer. */
    memcpy(reply, buffer, 3 * sizeof *reply);
    return rc;
}
static void register_close(void *context, uint32_t handle)
{
    (void)context;
    svcCloseHandle(handle);
}

FilmStatus film_camera_open_register_session(FilmRegisterTransport *reg)
{
    return film_register_open(reg, (FilmRegisterIo){NULL, register_open, register_exchange, register_close});
}

static FilmStatus hardware_exchange(FilmCamera *cam, bool writing, bool mcu,
                                    uint16_t address, uint16_t *value)
{
    if(atomic_load(&cam->debug_mode)&&cam->exposure_trace){fprintf(cam->exposure_trace,"MANUAL begin %s %s %04x\n",writing?"write":"read",mcu?"mcu":"reg",address);fflush(cam->exposure_trace);}
    FilmStatus status = film_register_access(&cam->exposure_transport, writing, mcu, address, value);
    cam->last_result = cam->exposure_transport.native_result;
    if (cam->exposure_trace && (FILM_CAMERA_VERBOSE || atomic_load(&cam->debug_mode) || status != FILM_OK))
        fprintf(cam->exposure_trace, "HW15 ms=%llu %s %s %04x %u %08lX\n",
                (unsigned long long)osGetTime(), writing ? "write" : "read",
                mcu ? "mcu" : "reg", address, *value, (unsigned long)cam->last_result);
    return status;
}

static FilmStatus hardware_read(void *context, bool mcu, uint16_t a, uint16_t *v)
{
    *v = 0;
    return hardware_exchange(context, false, mcu, a, v);
}
static FilmStatus hardware_write(void *context, bool mcu, uint16_t a, uint16_t v)
{
    return hardware_exchange(context, true, mcu, a, &v);
}
static void hardware_delay(void *context, unsigned ms)
{
    (void)context;
    svcSleepThread((s64)ms * 1000000);
}

static FilmStatus hardware_seed(FilmCamera *cam)
{
    /* Follow the proven single-receive order for every seed. Each frame
     * must succeed and stop safely before the same buffer can be reused. */
    FilmImage image = {WIDTH, HEIGHT, cam->format, linearMemAlign(CAMERA_BYTES, 0x80)};
    if (!image.pixels) return FILM_NOMEM;
    FilmStatus status = FILM_OK;
    for (unsigned i = 0; i < FILM_HW_SEED_FRAMES; ++i) {
        status = film_camera_receive(cam, &image, false, NULL);
        if (cam->exposure_trace) fprintf(cam->exposure_trace, "HW15 native_seed frame=%u status=%s result=%08lX\n",
                i, film_status_name(status), (unsigned long)cam->last_result);
        if (status != FILM_OK) break;
    }
    if(cam->dma_safe)linearFree(image.pixels);
    return status;
}

FilmStatus film_camera_enable_manual_exposure(FilmCamera *cam, FILE *local_trace)
{
    if (!cam || !cam->initialized || cam->streaming || cam->preview_event || !cam->dma_safe ||
        cam->zoom != 1) return FILM_STATE;
    if (cam->exposure.active || cam->exposure.saved_valid) return FILM_STATE;
    if (cam->sensor != FILM_CAMERA_REAR1) return FILM_UNSUPPORTED;
    cam->exposure_requested = true;
    cam->exposure = (FilmHardwareExposure){0};
    cam->exposure_trace = local_trace;
    cam->preview_stage = "cam:c open";
    FilmStatus status = film_camera_open_register_session(&cam->exposure_transport);
    cam->last_result = cam->exposure_transport.native_result;
    if (status != FILM_OK) { cam->exposure.failed = true; film_camera_close_manual_exposure(cam); return status; }
    cam->preview_stage = "native setup";
    Result rc = CAMU_SetPhotoMode(SELECT_OUT1, PHOTO_MODE_NORMAL);
    if (R_SUCCEEDED(rc)) rc = CAMU_SetFrameRate(SELECT_OUT1, FRAME_RATE_15);
    if (R_SUCCEEDED(rc)) rc = CAMU_SetExposure(SELECT_OUT1, 0);
    if (R_SUCCEEDED(rc)) rc = CAMU_SetAutoWhiteBalance(SELECT_OUT1, true);
    if (R_SUCCEEDED(rc)) rc = CAMU_SetAutoExposure(SELECT_OUT1, true);
    cam->last_result = rc;
    status = R_SUCCEEDED(rc) ? FILM_OK : FILM_DEVICE;
    if (status == FILM_OK) {
        cam->preview_stage = "native seed";
        status = hardware_seed(cam);
    }
    if (status == FILM_OK) {
        cam->preview_stage = "native lock";
        rc = CAMU_SetAutoWhiteBalance(SELECT_OUT1, false);
        if (R_SUCCEEDED(rc)) rc = CAMU_SetAutoExposure(SELECT_OUT1, false);
        cam->last_result = rc;
        if (R_FAILED(rc)) status = FILM_DEVICE;
    }
    if(status==FILM_OK){bool ae=true;rc=film_camera_read_bool(0x1a,SELECT_OUT1,&ae,local_trace);cam->last_result=rc;
        if(R_FAILED(rc)||ae)status=FILM_DEVICE;}
    if (status == FILM_OK) {
        cam->preview_stage = "register init";
        status = film_hardware_begin(&cam->exposure,
        (FilmHardwareIo){cam, hardware_read, hardware_write, hardware_delay},
        "film-camera-manual-setup/v1");
    }
    if(local_trace){fprintf(local_trace, "MANUAL source=film-camera-manual-setup/v1 begin=%s nominal_EV_only=1\n", film_status_name(status));
    fflush(local_trace);}
    if (status != FILM_OK) { cam->exposure.failed = true; film_camera_close_manual_exposure(cam); }
    return status;
}


FilmStatus film_camera_progress_manual_exposure(FilmCamera *cam)
{
    if (!cam->exposure_requested || !cam->exposure.active || cam->exposure.failed) return FILM_STATE;
    if (cam->exposure.ready) return FILM_OK;
    /* The transition frame writes ISP gains. Read-only settle checks can
     * run with the producer on, but every check precedes the next DMA arm. */
    if (cam->preview_event || (!cam->exposure.phase && cam->exposure.remaining == 1 &&
        (cam->streaming || !cam->dma_safe))) return FILM_STATE;
    FilmStatus status = film_hardware_frame(&cam->exposure);
    if (cam->exposure_trace) fprintf(cam->exposure_trace, "MANUAL settle remaining=%u ready=%d status=%s\n",
        cam->exposure.remaining, cam->exposure.ready, film_status_name(status));
    return status;
}

FilmStatus film_camera_verify_manual_capture(FilmCamera *cam)
{
    if (!cam->exposure_requested || !cam->exposure.ready || cam->exposure.failed) return FILM_STATE;
    bool ae=true;
    Result rc=film_camera_read_bool(0x1a,SELECT_OUT1,&ae,atomic_load(&cam->debug_mode)?cam->runtime_log:NULL);
    cam->last_result=rc;
    if (R_FAILED(rc) || ae) {
        cam->exposure.failed = true;
        cam->exposure.ready = false;
        return FILM_STATE;
    }
    return film_hardware_verify(&cam->exposure);
}

void film_camera_close_manual_exposure(FilmCamera *cam)
{
    uint32_t result = cam->last_result;
    FilmStatus restored = film_hardware_restore(&cam->exposure);
    if (cam->exposure_trace) {
        fprintf(cam->exposure_trace, "MANUAL restore=%s\n", film_status_name(restored));
        fflush(cam->exposure_trace);
    }
    film_register_close(&cam->exposure_transport);
    cam->last_result = result;
}

typedef struct {
    uint16_t base, mode;
    const char *stage;
} NativeAeReadback;

static unsigned native_ae_base(int level)
{
    return film_native_ae_base_targets[level - FILM_EXPOSURE_MIN];
}

static unsigned native_ae_mode(int level)
{
    return level ? FILM_NATIVE_AE_COMPENSATED_MODE : FILM_NATIVE_AE_NEUTRAL_MODE;
}

static FilmStatus verify_native_ae_idle(FilmRegisterTransport *reg, int level, NativeAeReadback *readback)
{
    readback->stage = "read_base";
    FilmStatus status = film_register_access(reg, false, true, FILM_NATIVE_AE_BASE_REGISTER, &readback->base);
    if (status != FILM_OK) return status;
    readback->stage = "read_sequence";
    status = film_register_access(reg, false, true, FILM_NATIVE_AE_SEQUENCE_REGISTER, &readback->mode);
    if (status != FILM_OK) return status;
    if (readback->base != native_ae_base(level)) {
        readback->stage = "base_mismatch";
        return FILM_STATE;
    }
    if (readback->mode != native_ae_mode(level)) {
        readback->stage = "sequence_mismatch";
        return FILM_STATE;
    }
    readback->stage = "verified";
    return FILM_OK;
}

static void log_native_ae_sample(FilmRegisterTransport *reg, FILE *log)
{
    static const struct { bool mcu; uint16_t address; const char *name; } sample[] = {
        {true, 0xa206, "effective_target"},
        {false, 0x3012, "coarse"}, {false, 0x3014, "fine"}, {false, 0x300a, "frame_lines"},
        {false, 0x3056, "gain_gr"},
        {true, 0xa21b, "ae_index"}, {true, 0xa20c, "ae_max_index"},
        {true, 0xa21c, "ae_virtual_gain"}, {true, 0xa20e, "ae_max_virtual_gain"},
    };
    fputs("Native AE idle sample", log);
    for (unsigned i = 0; i < sizeof sample / sizeof sample[0]; ++i) {
        uint16_t value = 0;
        FilmStatus status = film_register_access(reg, false, sample[i].mcu, sample[i].address, &value);
        if (status == FILM_OK) fprintf(log, " %s=%u", sample[i].name, value);
        else fprintf(log, " %s=%s", sample[i].name, film_status_name(status));
    }
    fputc('\n', log);
}

static FilmStatus apply_native_ae_idle(FilmCamera *cam, int level, FilmAeRegion window,
                                      bool program_window, const char *operation,
                                      FilmRegisterTransport *borrowed)
{
    bool rear = cam->sensor == FILM_CAMERA_REAR1;
    u32 select = rear ? SELECT_OUT1 : cam->sensor == FILM_CAMERA_REAR2 ? SELECT_OUT2 : SELECT_IN1;
    FILE *trace = atomic_load(&cam->debug_mode) ? cam->runtime_log : NULL;
    u64 start_ms = osGetTime(), command_done_ms = 0;
    NativeAeReadback readback = {.stage = "ae_flag"};
    bool enabled = false;
    Result rc = film_camera_read_bool(0x1a, select, &enabled, trace);
    if (R_SUCCEEDED(rc) && !enabled) {
        rc = CAMU_SetAutoExposure(select, true);
        if (R_SUCCEEDED(rc)) rc = film_camera_read_bool(0x1a, select, &enabled, trace);
    }
    FilmStatus status = R_SUCCEEDED(rc) && enabled ? FILM_OK : FILM_DEVICE;
    FilmRegisterTransport owned = {0};
    FilmRegisterTransport *reg = borrowed ? borrowed : &owned;
    if (status == FILM_OK && rear && !borrowed) {
        readback.stage = "open_registers";
        status = film_camera_open_register_session(reg);
    }
    if (status == FILM_OK && program_window) {
        readback.stage = "set_window";
        rc = CAMU_SetAutoExposureWindow(select, (s16)window.x, (s16)window.y, (s16)window.width, (s16)window.height);
        if (R_FAILED(rc)) status = FILM_DEVICE;
    }
    if (status == FILM_OK) {
        readback.stage = "set_level";
        rc = CAMU_SetExposure(select, (s8)level);
        command_done_ms = osGetTime();
        if (R_FAILED(rc)) status = FILM_DEVICE;
        else if (rear) status = verify_native_ae_idle(reg, level, &readback);
    }
    cam->last_result = R_FAILED(rc) || !rear ? (uint32_t)rc : reg->native_result;
    if (cam->runtime_log) {
        fprintf(cam->runtime_log,
            "source=film-camera-native-exposure/v1 meter_source=film-camera-ae-window/v1 "
            "op=%s stage=%s prev=%d requested=%d x=%u y=%u w=%u h=%u window_write=%u "
            "base=%u expected_base=%u mode=%u expected_mode=%u start_ms=%llu reply_ms=%llu end_ms=%llu status=%s rc=%08lx\n",
            operation, readback.stage, cam->native_ae_level, level, window.x, window.y, window.width,
            window.height, program_window, readback.base, rear ? native_ae_base(level) : 0,
            readback.mode, rear ? native_ae_mode(level) : 0, (unsigned long long)start_ms,
            (unsigned long long)command_done_ms, (unsigned long long)osGetTime(), film_status_name(status),
            (unsigned long)cam->last_result);
        if (trace && reg->register_handle) log_native_ae_sample(reg, trace);
        if (trace || status != FILM_OK) fflush(cam->runtime_log);
    }
    film_register_close(&owned);
    return status;
}

static FilmStatus configure_native_ae(FilmCamera *cam, int level, FilmAeRegion region,
                                       FilmRegisterTransport *borrowed)
{
    if (!film_runtime_source_valid("film-camera-native-exposure/v1") ||
        !film_runtime_source_valid("film-camera-ae-window/v1")) return FILM_STATE;
    if (!cam || !film_ae_region_valid(region) ||
        level < FILM_EXPOSURE_MIN || level > FILM_EXPOSURE_MAX) return FILM_INVALID;
    if (!cam->initialized || cam->exposure_requested ||
        cam->exposure_mode != FILM_EXPOSURE_NATIVE_AE) return FILM_STATE;
    if (cam->sensor != FILM_CAMERA_REAR1 && (level || !film_ae_region_is_full(region)))
        return FILM_UNSUPPORTED;

    bool was_applied = cam->ae_window_applied;
    bool same_window = was_applied && !memcmp(&region, &cam->ae_window, sizeof region);
    bool restoring = borrowed != NULL;
    if (!restoring && same_window && level == cam->native_ae_level) return FILM_OK;
    FilmStatus status = film_camera_preview_stop(cam);
    if (status != FILM_OK) return status;
    if (cam->streaming || cam->preview_event || !cam->dma_safe) {
        if (!restoring) film_camera_abandon(cam);
        return FILM_STATE;
    }

    cam->ae_window_applied = false;
    film_camera_raw_invalidate(cam);
    status = apply_native_ae_idle(cam, level, region, restoring || !same_window,
                                 restoring ? "raw_restore" : "set", borrowed);
    if (status == FILM_OK) {
        cam->ae_window = region;
        cam->native_ae_level = level;
        cam->ae_window_applied = true;
    } else if (!restoring) {
        uint32_t rejected_result = cam->last_result;
        if (was_applied && apply_native_ae_idle(cam, cam->native_ae_level, cam->ae_window,
                                               true, "rollback", NULL) == FILM_OK)
            cam->ae_window_applied = true;
        else film_camera_close(cam);
        cam->last_result = rejected_result;
    }
    return status;
}

FilmStatus film_camera_configure_native_ae(FilmCamera *cam, int level, FilmAeRegion region)
{
    return configure_native_ae(cam, level, region, NULL);
}

FilmStatus film_camera_restore_native_ae(FilmCamera *cam, FilmRegisterTransport *reg)
{
    if (!cam || !cam->ae_window_applied || !reg || !reg->register_handle) return FILM_STATE;
    return configure_native_ae(cam, cam->native_ae_level, cam->ae_window, reg);
}

FilmStatus film_camera_verify_native_ae(FilmCamera *cam, FilmRegisterTransport *reg)
{
    if (!cam || !reg || !reg->register_handle || !cam->initialized || cam->sensor != FILM_CAMERA_REAR1 ||
        !cam->ae_window_applied || cam->native_ae_level < FILM_EXPOSURE_MIN || cam->native_ae_level > FILM_EXPOSURE_MAX ||
        cam->streaming || cam->preview_event || !cam->dma_safe) return FILM_STATE;
    NativeAeReadback readback = {0};
    FilmStatus status = verify_native_ae_idle(reg, cam->native_ae_level, &readback);
    cam->last_result = reg->native_result;
    if (status != FILM_OK && cam->runtime_log)
        fprintf(cam->runtime_log, "Native AE before RAW level=%d stage=%s base=%u expected_base=%u "
                "mode=%u expected_mode=%u status=%s rc=%08lx\n", cam->native_ae_level, readback.stage,
                readback.base, native_ae_base(cam->native_ae_level), readback.mode,
                native_ae_mode(cam->native_ae_level), film_status_name(status), (unsigned long)cam->last_result);
    return status;
}

FilmStatus film_camera_select_exposure_mode(FilmCamera *cam, FilmExposureMode mode,
                                            int compensation, FilmAeRegion region, FILE *trace)
{
    if (!film_runtime_source_valid("film-camera-exposure-mode/v1")) return FILM_STATE;
    if (!cam || !cam->initialized || (unsigned)mode > FILM_EXPOSURE_MANUAL ||
        compensation < FILM_EXPOSURE_MIN || compensation > FILM_EXPOSURE_MAX ||
        !film_ae_region_valid(region)) return FILM_INVALID;
    if (cam->sensor != FILM_CAMERA_REAR1 &&
        (mode == FILM_EXPOSURE_MANUAL || compensation || !film_ae_region_is_full(region)))
        return FILM_UNSUPPORTED;
    FilmStatus status = film_camera_preview_stop(cam);
    if (status != FILM_OK) return status;
    if (cam->streaming || cam->preview_event || !cam->dma_safe) return FILM_STATE;
    film_camera_raw_invalidate(cam);
    cam->ae_window_applied = false;
    if (cam->exposure_requested) {
        status = film_hardware_restore(&cam->exposure);
        film_register_close(&cam->exposure_transport);
        cam->exposure_requested = false;
        cam->exposure_trace = NULL;
        cam->exposure = (FilmHardwareExposure){0};
    }
    if (status == FILM_OK && mode == FILM_EXPOSURE_MANUAL) {
        unsigned preview_zoom = cam->zoom;
        status = film_camera_set_zoom(cam, 1);
        if (status == FILM_OK) status = film_camera_enable_manual_exposure(cam, trace);
        if (status == FILM_OK) status = film_camera_set_zoom(cam, preview_zoom);
    } else if (status == FILM_OK) {
        u32 select = cam->sensor == FILM_CAMERA_REAR1 ? SELECT_OUT1 :
                     cam->sensor == FILM_CAMERA_REAR2 ? SELECT_OUT2 : SELECT_IN1;
        Result rc = CAMU_SetAutoWhiteBalance(select, true);
        cam->last_result = rc;
        status = R_SUCCEEDED(rc) ? FILM_OK : FILM_DEVICE;
        if (status == FILM_OK) {
            cam->exposure_mode = FILM_EXPOSURE_NATIVE_AE;
            status = film_camera_configure_native_ae(cam, compensation, region);
        }
    }
    if (status == FILM_OK) cam->exposure_mode = mode;
    if (trace) fprintf(trace, "source=film-camera-exposure-mode/v1 mode=%s status=%s native_comp=%d\n",
        mode == FILM_EXPOSURE_MANUAL ? "manual" : "native_AE", film_status_name(status), compensation);
    if (status != FILM_OK) {
        cam->exposure.failed = mode == FILM_EXPOSURE_MANUAL;
        film_camera_close(cam);
    }
    return status;
}
