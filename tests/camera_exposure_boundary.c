#include <3ds.h>
#include "platform_camera.h"
#include "roll.h"
#include "raw_darkroom.h"

#include <assert.h>
#include <dirent.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

static uint16_t registers[65536];
static u32 ipc[64];
static bool service_ae, service_awb, dma_pending, ignore_level, window_error, reset_target;
static unsigned stops, closes, level_calls, window_calls, seed_frames, fail_seed, finished_reads, zoom_writes;
static Result wait_result;
static FilmAeRegion observed_window;
static FilmCamera *raw_owner;
static unsigned receives, raw_receives, raw_stops;
static bool wb_drift, wb_read_error;
static enum { CCM_GOOD, CCM_DRIFT, CCM_REFERENCE, CCM_ERROR } ccm_case;
static const int16_t measured_ccm[9]={421,-79,-79,-83,384,-30,-7,-106,375};
static bool fail_restore, bad_low2, fail_raw_wait;
static uint64_t hardware_tick;
static unsigned fail_register_address, fail_stop_at, rejected_window;
static bool register_session_open;
static unsigned register_opens, register_closes, nested_register_attempts;
static uint16_t effective_target_override;
static int wrong_sequence_at_level;
static void *quarantined_dma;

static FilmCamera reset(void)
{
    assert(!register_session_open);
    memset(registers, 0, sizeof registers);
    registers[0xa206] = 92;
    registers[0xa24f] = 95;
    registers[0] = 0x2280;
    registers[0x300a] = 704;
    registers[0x300c] = 900;
    registers[0x3014] = 20;
    registers[0x221f] = 128;
    registers[0xa104] = 3;
    for (unsigned a = 0x32d4; a <= 0x32da; a += 2) registers[a] = 133;
    service_ae = service_awb = dma_pending = ignore_level = window_error = reset_target = false;
    stops = closes = level_calls = window_calls = seed_frames = fail_seed = finished_reads = zoom_writes = 0;
    wait_result = 0;
    receives = raw_receives = raw_stops = 0;
    raw_owner = NULL;
    fail_restore = bad_low2 = fail_raw_wait = false;
    fail_register_address = fail_stop_at = rejected_window = 0;
    register_opens = register_closes = nested_register_attempts = 0;
    effective_target_override = 0;
    wrong_sequence_at_level = 6;
    observed_window = film_ae_region_default();
    quarantined_dma = NULL;
    hardware_tick = 0;
    return (FilmCamera){.initialized=true, .sensor=FILM_CAMERA_REAR1, .port=PORT_CAM1,
                        .dma_safe=true, .zoom=1, .format=FILM_YUYV};
}

Result srvGetServiceHandle(Handle *handle, const char *name)
{
    assert(!strcmp(name, "cam:c"));
    if (register_session_open) {
        /* A real blocking request here waits for this same owner. Return an
         * error in the shim so a self-deadlock fails the test immediately. */
        ++nested_register_attempts;
        return -1;
    }
    register_session_open = true;
    ++register_opens;
    *handle = 7;
    return 0;
}
u32 *getThreadCommandBuffer(void) { return ipc; }
Result svcCloseHandle(Handle handle)
{
    if (handle == 7) {
        assert(register_session_open);
        register_session_open = false;
        ++register_closes;
    }
    return 0;
}
Result svcSendSyncRequest(Handle handle)
{
    assert(handle == 7 && register_session_open && ipc[1] == SELECT_OUT1 && !dma_pending);
    unsigned command = ipc[0] >> 16, address = ipc[2];
    if (command == 0x2d || command == 0x2e) {
        registers[address] = ipc[3];
        if (address == 0xa103 && ipc[3] == 5) {
            registers[address] = 0;
            if (registers[0xa11f])
                for (unsigned a = 0xa34e; a <= 0xa350; ++a) registers[a] = 128;
        }
        ipc[0] = (command << 16) | (1u << 6);
    } else {
        assert(command == 0x2f || command == 0x30);
        if (address && address == fail_register_address) return -1;
        ipc[0] = (command << 16) | (2u << 6);
        ipc[2] = registers[address];
    }
    ipc[1] = 0;
    return 0;
}
Result CAMU_SetAutoExposure(u32 select, bool enabled)
{
    assert(select == SELECT_OUT1 && !dma_pending);
    service_ae = enabled;
    if(registers[0xa102]>=14)registers[0xa102]=enabled?15:14;
    registers[0xa11d] = enabled ? 1 : 0;
    return 0;
}
Result CAMU_SetAutoWhiteBalance(u32 select, bool enabled)
{
    assert(select == SELECT_OUT1 && !dma_pending);
    service_awb = enabled;
    return 0;
}
Result CAMU_SetExposure(u32 select, s8 level)
{
    static const uint16_t targets[] = {39, 45, 51, 58, 62, 92, 80, 95, 109, 134, 155};
    assert(select == SELECT_OUT1 && !dma_pending && level >= -5 && level <= 5);
    ++level_calls;
    unsigned offset = reset_target ? (640 - observed_window.width) / 160 : 0;
    if (!ignore_level) {
        registers[0xa24f] = targets[level + 5] + 3;
        registers[0xa11d] = level == wrong_sequence_at_level ? 0 : level ? 2 : 1;
        registers[0xa206] = effective_target_override ? effective_target_override : targets[level + 5] + offset;
    }
    return 0;
}
Result CAMU_SetAutoExposureWindow(u32 select, s16 x, s16 y, s16 w, s16 h)
{
    assert(select == SELECT_OUT1 && service_ae && !dma_pending);
    observed_window = (FilmAeRegion){x,y,w,h};
    if (reset_target) registers[0xa206] = 92 + (640 - w) / 160;
    ++window_calls;
    return window_error || w == rejected_window ? -1 : 0;
}
Result CAMU_SetPhotoMode(u32 select, CAMU_PhotoMode mode)
{ assert(select == SELECT_OUT1 && mode == PHOTO_MODE_NORMAL && !dma_pending); return 0; }
Result CAMU_SetFrameRate(u32 select, CAMU_FrameRate rate)
{ assert(select == SELECT_OUT1 && rate == FRAME_RATE_15 && !dma_pending); return 0; }
uint32_t film_camera_read_bool(unsigned command, unsigned arg, bool *value, FILE *log)
{
    (void)log;
    assert(arg == SELECT_OUT1);
    if (command == 8) { ++finished_reads; *value = true; }
    else if (command == 0x1a) *value = service_ae;
    else { assert(command == 0x1c); *value = service_awb; }
    return 0;
}
void *linearMemAlign(size_t size, size_t align)
{
    void *pixels = NULL;
    assert(posix_memalign(&pixels, align, size) == 0);
    return pixels;
}
void linearFree(void *pixels) { assert(pixels != quarantined_dma); free(pixels); }
u64 osGetTime(void) { return 0; }
u64 svcGetSystemTick(void) { return ++hardware_tick; }
void svcSleepThread(s64 ns) { (void)ns; }
Result svcWaitSynchronization(Handle event, s64 timeout)
{ assert(event == 9 && timeout == 1500000000); return fail_raw_wait && receives == 2 ? 1 : wait_result; }

FilmStatus film_camera_preview_stop(FilmCamera *cam)
{
    if (dma_pending) {
        ++stops;
        dma_pending = cam->streaming = false;
        cam->preview_event = 0;
        cam->dma_safe = true;
    }
    return FILM_OK;
}
void film_camera_close(FilmCamera *cam)
{
    assert(!dma_pending);
    ++closes;
    cam->initialized = cam->ae_window_applied = false;
    film_camera_close_manual_exposure(cam);
}
void film_camera_abandon(FilmCamera *cam)
{
    ++closes;
    cam->initialized = cam->ae_window_applied = false;
    film_register_close(&cam->exposure_transport);
}
FilmStatus film_camera_receive(FilmCamera *cam, FilmImage *frame, bool keep_stream, FilmCaptureTiming *timing)
{
    assert(service_ae && service_awb && cam->dma_safe && !keep_stream && !timing);
    assert(cam->zoom == 1 && frame->pixels && frame->width == 640 && frame->height == 480);
    return ++seed_frames == fail_seed ? FILM_DEVICE : FILM_OK;
}

FilmStatus film_camera_set_zoom(FilmCamera *cam, unsigned zoom)
{
    assert(cam->initialized && !dma_pending && !cam->streaming && !cam->preview_event && cam->dma_safe);
    assert(zoom == 1 || zoom == 2);
    if (cam->zoom != zoom) ++zoom_writes;
    cam->zoom = zoom;
    return FILM_OK;
}
uint32_t film_camera_stop_port(unsigned port, FILE *log, bool *dma_safe)
{
    (void)log;
    assert(port == PORT_CAM1 && dma_pending);
    ++raw_stops;
    if (raw_stops == fail_stop_at) { *dma_safe = false; return (uint32_t)-1; }
    dma_pending = false;
    *dma_safe = true;
    return 0;
}
Result GSPGPU_FlushDataCache(const void *buffer, u32 size)
{ assert(buffer && size == 614400 + 256 && !dma_pending); return 0; }
Result GSPGPU_InvalidateDataCache(const void *buffer, u32 size)
{ assert(buffer && size == 614400 + 256 && !dma_pending); return 0; }
Result CAMU_SetReceiving(Handle *event, void *dst, u32 port, u32 size, s16 transfer)
{
    assert(port == PORT_CAM1 && size == 614400 && transfer == 5120 && !dma_pending);
    assert(raw_owner && raw_owner->zoom == 1 && film_camera_preview_access(raw_owner) == FILM_STATE);
    assert(!raw_owner->dma_safe);
    assert(register_session_open);
    ++receives;
    bool raw = (registers[0x3330] & 0x40) != 0;
    bool manual = raw_owner->exposure_mode == FILM_EXPOSURE_MANUAL;
    if(receives==3 && raw_owner->ae_locked){
        assert(!raw && !service_ae && service_awb && registers[0xa11d]==0 && registers[0xa102]==14);
    } else if (receives == 3 && !manual) {
        assert(!raw && service_ae && service_awb && registers[0xa24f] == 158 && registers[0xa11d] == 2);
        assert(window_calls == 2 && observed_window.x == 240 && observed_window.y == 180 &&
               observed_window.width == 160 && observed_window.height == 120);
    } else assert(!service_ae && !service_awb);
    if (raw) {
        if (fail_stop_at == 2) quarantined_dma = dst;
        ++raw_receives;
        if(wb_drift)registers[0xa350]++;
        if(ccm_case==CCM_DRIFT)registers[0xa335]++;
        if(ccm_case==CCM_REFERENCE)registers[0x2332]++;
        if(ccm_case==CCM_ERROR)fail_register_address=0xa33e;
        assert(receives == 2 && registers[0x3006] == 479);
        if (manual) {
            unsigned index = raw_owner->exposure.step - FILM_HW_MIN;
            assert(registers[0x3012] == film_hw_coarse[index] && registers[0x3056] == film_hw_core[index] &&
                   registers[0x305c] == film_hw_core[index]);
        } else assert(registers[0x3012] == 120 && registers[0x3056] == 531 && registers[0x305c] == 537);
        unsigned char *pixels = dst;
        for (unsigned i = 0; i < size; i += 2) {
            pixels[i] = (i / 2) % 256;
            pixels[i + 1] = bad_low2 ? 4 : 3;
        }
        if (fail_restore) window_error = true;
    }
    dma_pending = true;
    *event = 9;
    return 0;
}
Result CAMU_StartCapture(u32 port)
{ assert(port == PORT_CAM1 && dma_pending); return 0; }

static void shutter(bool fail_recovery, bool corrupt_raw, bool timeout, unsigned zoom, FILE *trace)
{
    FilmCamera cam = reset();
    raw_owner = &cam;
    cam.transfer = 5120;
    registers[0x3006] = 487;
    registers[0x3008] = 647;
    registers[0x3040] = 0x25;
    registers[0x3012] = 120;
    registers[0x3056] = 531;
    registers[0x305c] = 537;
    FilmAeRegion center = film_ae_metering_region(FILM_AE_CENTER);
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_NATIVE_AE, 5, center, NULL) == FILM_OK);
    assert(film_camera_set_zoom(&cam, zoom) == FILM_OK);
    assert(film_camera_prepare_raw(&cam, trace) == FILM_OK);
    atomic_store(&cam.debug_mode, true); /* NULL/failed streams are also safe in debug mode. */
    assert(film_camera_preview_access(&cam) == FILM_OK);
    atomic_store(&cam.shutter_phase, FILM_SHUTTER_ACQUIRING);
    dma_pending = cam.streaming = true;
    cam.preview_event = 9;
    cam.dma_safe = false;
    fail_restore = fail_recovery;
    bad_low2 = corrupt_raw;
    fail_raw_wait = timeout;
    registers[0xa34e]=133;registers[0xa34f]=128;registers[0xa350]=105;
    if(wb_read_error)fail_register_address=0xa34f;
    for(unsigned i=0;i<9;i++){
        registers[0xa332+2*i]=(uint16_t)measured_ccm[i]>>8;
        registers[0xa333+2*i]=measured_ccm[i]&255;
    }
    registers[0x2332]=measured_ccm[0];
    FilmFrame frame = {.shot_wb={191,128,115},.shot_ccm={256,0,0,0,256,0,0,0,256}};
    unsigned opens_before_shutter = register_opens;
    FilmRawCaptureResult result = film_camera_capture_raw(&cam, &frame, trace);
    FilmStatus status = film_raw_capture_status(result);
    const uint8_t expected_wb[]={133,128,105};
    if(!result.raw_valid||wb_drift||wb_read_error)
        assert(!memcmp(frame.shot_wb,(uint8_t[3]){0},3));
    else assert(!memcmp(frame.shot_wb,expected_wb,3));
    if(!result.raw_valid||wb_drift||wb_read_error||ccm_case!=CCM_GOOD)
        assert(!film_shot_ccm_present(frame.shot_ccm));
    else assert(!memcmp(frame.shot_ccm,measured_ccm,sizeof measured_ccm));
    assert(!nested_register_attempts && !register_session_open && register_opens == register_closes &&
           register_opens == opens_before_shutter + 1);
    assert(stops == 1 && raw_receives == 1 && raw_stops == receives);
    assert(result.raw_arm_tick && result.camera_done_tick > result.raw_arm_tick);
    if (result.raw_valid) assert(result.raw_arm_tick < result.raw_valid_tick &&
                                 result.raw_valid_tick < result.camera_done_tick);
    else assert(!result.raw_valid_tick);
    assert(receives == (fail_recovery ? 2u : 3u));
    if (fail_recovery) assert(!cam.initialized && closes == 1 && result.camera_outcome == FILM_RAW_CAMERA_LOST);
    else assert(cam.initialized && !closes && cam.zoom == zoom && result.camera_outcome == FILM_RAW_CAMERA_RESTORED);
    if (corrupt_raw || timeout)
        assert(status == (timeout ? FILM_DEVICE : FILM_CORRUPT) && !result.raw_valid && !frame.source.pixels);
    else {
        assert(status == (fail_recovery ? FILM_DEVICE : FILM_OK) && result.raw_valid && frame.source.pixels);
        atomic_store(&cam.shutter_phase, FILM_SHUTTER_SAVING);
        assert(film_camera_preview_access(&cam) == FILM_STATE);
        char dir[] = "build/shutter-boundary.XXXXXX";
        assert(mkdtemp(dir));
        char path[128];
        snprintf(path, sizeof path, "%s/ROLL0001.DNG", dir);
        FilmRollSaveResult save;
        char missing[128];
        snprintf(missing, sizeof missing, "%s/no-directory/ROLL0001.DNG", dir);
        assert(film_roll_capture_save("film-roll-capture-save/v1", &frame, missing, dir, 1, &save) == FILM_IO);
        assert(!save.written && save.write_status == FILM_IO && save.verification_status != FILM_OK &&
               frame.source.pixels && cam.initialized == !fail_recovery);
        assert(film_roll_capture_save_timed("film-roll-capture-save/v1", &frame, path, dir, 1, &save,
                                           svcGetSystemTick) == FILM_OK);
        assert(result.camera_done_tick < save.write_finished_tick && save.write_finished_tick < save.verify_finished_tick);
        assert(save.written && save.verification_status == FILM_OK && save.preview_status == FILM_STATE);
        FilmFrame saved = {0};
        assert(film_frame_read(path, &saved) == FILM_OK);
        assert(!memcmp(frame.source.pixels, saved.source.pixels, 614400));
        assert(!memcmp(frame.shot_wb,saved.shot_wb,3));
        assert(!memcmp(frame.exposure_words,saved.exposure_words,sizeof saved.exposure_words));
        assert(saved.exposure_words[0]==120&&saved.exposure_words[1]==20);
        assert(saved.exposure_words[2]==531&&saved.exposure_words[5]==537);
        assert(!memcmp(frame.shot_ccm,saved.shot_ccm,sizeof frame.shot_ccm));
        FilmRawIsp isp;
        if(wb_drift||wb_read_error||ccm_case!=CCM_GOOD)assert(film_shot_isp(&saved,&isp)==FILM_STATE);
        else {
            assert(film_shot_isp(&saved,&isp)==FILM_OK);
            assert(isp.ccm[0]==421.f/263&&isp.ccm[1]==-79.f/263);
            assert(isp.ccm[4]==384.f/271&&isp.ccm[7]==-106.f/262);
            assert(isp.wb[0]==133.f/128 && isp.wb[1]==1 && isp.wb[2]==105.f/128);
        }
        assert(saved.source.pixels[0] == 0 && saved.source.pixels[1] == 3 && saved.source.pixels[2] == 1);
        film_frame_free(&saved);
        DIR *files = opendir(dir);
        assert(files);
        unsigned originals = 0;
        for (struct dirent *entry; (entry = readdir(files));) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            assert(!strcmp(entry->d_name, "ROLL0001.DNG"));
            ++originals;
        }
        assert(originals == 1 && closedir(files) == 0);
        assert(unlink(path) == 0 && rmdir(dir) == 0);
    }
    film_frame_free(&frame);
    atomic_store(&cam.shutter_phase, FILM_SHUTTER_DONE);
    assert(film_camera_preview_access(&cam) == FILM_STATE);
    /* Production releases ownership only after the thread handle joins. */
    atomic_store(&cam.shutter_phase, FILM_SHUTTER_IDLE);
    assert(film_camera_preview_access(&cam) == (cam.initialized ? FILM_OK : FILM_STATE));
}

static void unsafe_stop(void)
{
    FilmCamera cam = reset();
    raw_owner = &cam;
    cam.transfer = 5120;
    registers[0x3006] = 487;
    registers[0x3008] = 647;
    registers[0x3040] = 0x25;
    registers[0x3012] = 120;
    registers[0x3056] = 531;
    registers[0x305c] = 537;
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_NATIVE_AE, 5,
        film_ae_metering_region(FILM_AE_CENTER), NULL) == FILM_OK);
    assert(film_camera_prepare_raw(&cam, NULL) == FILM_OK);
    atomic_store(&cam.shutter_phase, FILM_SHUTTER_ACQUIRING);
    fail_stop_at = 2;
    FilmFrame frame = {0};
    FilmRawCaptureResult result = film_camera_capture_raw(&cam, &frame, NULL);
    assert(result.camera_outcome == FILM_RAW_CAMERA_LOST && result.dma_quarantined);
    assert(!result.raw_valid && !frame.source.pixels && !cam.initialized);
    assert(raw_stops == 2 && receives == 2 && raw_receives == 1 && closes == 1);
    assert(registers[0x3330] & 0x40); /* No register restore after loss of DMA proof. */
    assert(quarantined_dma);
    free(quarantined_dma); /* Test process emulates device ownership ending. */
    quarantined_dma = NULL;
}

static FilmStatus native_idle_action(FilmCamera *cam, bool restore)
{
    FilmRegisterTransport reg = {0};
    assert(film_camera_open_register_session(&reg) == FILM_OK);
    FilmStatus status = restore ? film_camera_restore_native_ae(cam, &reg) : film_camera_verify_native_ae(cam, &reg);
    assert(register_session_open);
    film_register_close(&reg);
    return status;
}

static void native_effective_target_drift(void)
{
    FilmCamera cam = reset();
    FilmAeRegion full = film_ae_metering_region(FILM_AE_GLOBAL);
    FilmAeRegion center = film_ae_metering_region(FILM_AE_CENTER);
    assert(film_camera_configure_native_ae(&cam, 0, full) == FILM_OK);
    assert(film_camera_configure_native_ae(&cam, 2, full) == FILM_OK);
    /* An adjusted effective target can differ at zero and even coincide at
     * adjacent settings. Model that without dropping the firmware write. */
    effective_target_override = 94;
    assert(film_camera_configure_native_ae(&cam, 3, full) == FILM_OK);
    assert(film_camera_configure_native_ae(&cam, 3, center) == FILM_OK);
    assert(film_camera_configure_native_ae(&cam, 4, center) == FILM_OK);
    assert(film_camera_configure_native_ae(&cam, 5, center) == FILM_OK);
    for (int level = 4; level >= -5; --level)
        assert(film_camera_configure_native_ae(&cam, level, center) == FILM_OK);
    assert(native_idle_action(&cam, false) == FILM_OK && !closes && level_calls == 16);
    effective_target_override = 95;
    assert(film_camera_restore_native_ae(&cam, NULL) == FILM_STATE);
    assert(native_idle_action(&cam, true) == FILM_OK && level_calls == 17);
    assert(registers[0xa206] == 95 && registers[0xa24f] == 42 && cam.native_ae_level == -5);
}

static void native(void)
{
    FilmCamera cam = reset();
    FilmAeRegion full = film_ae_metering_region(FILM_AE_GLOBAL);
    FilmAeRegion center = film_ae_metering_region(FILM_AE_CENTER);

    /* Firmware recomputes the target at the window boundary. Every preset
     * keeps the entire signed range, including reversal from +5 through zero. */
    reset_target = true;
    const FilmAeRegion windows[] = {full, center};
    const uint16_t offsets[] = {0, 3};
    for (unsigned n = 0; n < sizeof windows / sizeof windows[0]; ++n) {
        assert(film_camera_configure_native_ae(&cam, 5, windows[n]) == FILM_OK);
        assert(registers[0xa24f] == 158 && registers[0xa206] == 155 + offsets[n]);
        unsigned applied_windows = window_calls;
        for (int level = 4; level >= -5; --level) {
            dma_pending = cam.streaming = true;
            cam.preview_event = 9;
            cam.dma_safe = false;
            assert(film_camera_configure_native_ae(&cam, level, windows[n]) == FILM_OK);
            assert(cam.native_ae_level == level && cam.ae_window_applied && cam.initialized);
            assert(native_idle_action(&cam, false) == FILM_OK);
            if (level == 0) assert(registers[0xa24f] == 95 && registers[0xa11d] == 1);
        }
        assert(window_calls == applied_windows && registers[0xa24f] == 42 && registers[0xa206] == 39 + offsets[n]);
    }
    assert(stops == 20 && window_calls == 2 && !closes);
    unsigned writes = level_calls;
    assert(film_camera_configure_native_ae(&cam, -5, center) == FILM_OK);
    assert(level_calls == writes && window_calls == 2);
    service_ae = false;
    assert(native_idle_action(&cam, true) == FILM_OK);
    assert(service_ae && registers[0xa24f] == 42 && observed_window.x == 240 &&
           observed_window.height == 120 && window_calls == 3);

    /* A command with no sensor effect and a window rejection both leave the
     * last proven configuration usable, after one checked rollback. */
    cam = reset();
    assert(film_camera_configure_native_ae(&cam, 0, full) == FILM_OK);
    ignore_level = true;
    assert(film_camera_configure_native_ae(&cam, -5, center) == FILM_STATE);
    assert(cam.initialized && cam.ae_window_applied && cam.native_ae_level == 0 && !closes);
    assert(film_ae_region_is_full(cam.ae_window) && window_calls == 3);
    ignore_level = false;
    rejected_window = center.width;
    assert(film_camera_configure_native_ae(&cam, -5, center) == FILM_DEVICE);
    assert(cam.initialized && cam.ae_window_applied && film_ae_region_is_full(cam.ae_window));
    assert(window_calls == 5 && !closes);
    rejected_window = 0;
    assert(film_camera_configure_native_ae(&cam, -5, center) == FILM_OK);
    assert(cam.native_ae_level == -5 && registers[0xa24f] == 42);
    registers[0xa206] = 92;
    assert(native_idle_action(&cam, false) == FILM_OK);
    registers[0xa24f] = 95;
    assert(native_idle_action(&cam, false) == FILM_STATE);
    registers[0xa24f] = 42;
    wrong_sequence_at_level = -4;
    writes = level_calls;
    assert(film_camera_configure_native_ae(&cam, -4, center) == FILM_STATE);
    assert(cam.initialized && cam.native_ae_level == -5 && level_calls == writes + 2);
    assert(native_idle_action(&cam, false) == FILM_OK);
    registers[0xa11d] = 1;
    assert(native_idle_action(&cam, false) == FILM_STATE);

    cam = reset();
    window_error = true;
    assert(film_camera_configure_native_ae(&cam, 0, center) == FILM_DEVICE);
    assert(!cam.ae_window_applied && closes == 1);
}

static void manual(void)
{
    FilmCamera cam = reset();
    FilmAeRegion full = film_ae_region_default();
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_MANUAL, 0, full, NULL) == FILM_OK);
    assert(seed_frames == FILM_HW_SEED_FRAMES && cam.exposure.active && !cam.exposure.ready && !service_ae);
    assert(film_camera_verify_manual_capture(&cam) == FILM_STATE);
    for (unsigned i = 0; i < FILM_HW_NORMALIZE + FILM_HW_GAIN_SETTLE; ++i) {
        assert(!cam.exposure.ready);
        assert(film_camera_progress_manual_exposure(&cam) == FILM_OK);
    }
    assert(film_camera_verify_manual_capture(&cam) == FILM_OK);
    assert(film_hardware_step(&cam.exposure, 3, "film-camera-exposure/v1") == FILM_OK);
    assert(!cam.exposure.ready && film_camera_verify_manual_capture(&cam) == FILM_STATE);
    for (unsigned i = 0; i < FILM_HW_GAIN_SETTLE; ++i)
        assert(film_camera_progress_manual_exposure(&cam) == FILM_OK);
    assert(film_camera_verify_manual_capture(&cam) == FILM_OK);
    assert(registers[0x3012] == 256 && registers[0x3056] == 544 && registers[0x305c] == 544);
    service_ae = true;
    assert(film_camera_verify_manual_capture(&cam) == FILM_STATE);
    assert(!cam.exposure.ready && cam.exposure.failed);
    film_camera_close(&cam);

    cam = reset();
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_MANUAL, 0, full, NULL) == FILM_OK);
    for (unsigned i = 0; i < FILM_HW_NORMALIZE + FILM_HW_GAIN_SETTLE; ++i)
        assert(film_camera_progress_manual_exposure(&cam) == FILM_OK);
    ++registers[0x305a];
    assert(film_camera_verify_manual_capture(&cam) == FILM_STATE);
    assert(!cam.exposure.ready && cam.exposure.failed);
    film_camera_close(&cam);

    cam = reset();
    fail_seed = 2;
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_MANUAL, 0, full, NULL) == FILM_DEVICE);
    assert(seed_frames == 2 && cam.exposure.failed && !cam.exposure.ready && closes == 1);
}
static void rapid_switches(void)
{
    const char *source = "film-camera-shutter-raw/v1";
    FilmCamera cam = reset();
    FilmAeRegion full = film_ae_region_default();
    FilmAeRegion center = film_ae_metering_region(FILM_AE_CENTER);
    FILE *trace = tmpfile();
    assert(trace);

    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_NATIVE_AE, 5, center, trace) == FILM_OK);
    assert(film_camera_raw_shutter_readiness(source, &cam) == FILM_SHUTTER_PREPARING);
    assert(film_camera_set_zoom(&cam, 2) == FILM_OK);
    dma_pending = cam.streaming = true;
    cam.preview_event = 9;
    cam.dma_safe = false;
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_MANUAL, 5, center, trace) == FILM_OK);
    assert(cam.zoom == 2 && zoom_writes == 3 && stops == 1 && seed_frames == FILM_HW_SEED_FRAMES);
    assert(film_camera_raw_shutter_readiness(source, &cam) == FILM_SHUTTER_SETTLING);
    assert(film_camera_raw_shutter_check(source, &cam) == FILM_STATE);
    assert(film_camera_preview_access(&cam) == FILM_OK);

    /* Switch back before the manual owner has settled, then immediately
     * replace the metering window. Neither transition may keep old proof. */
    assert(film_camera_progress_manual_exposure(&cam) == FILM_OK);
    dma_pending = cam.streaming = true;
    cam.preview_event = 9;
    cam.dma_safe = false;
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_NATIVE_AE, 5, center, trace) == FILM_OK);
    assert(stops == 2);
    assert(cam.zoom == 2 && !cam.exposure_requested && service_ae && registers[0xa24f] == 158);
    assert(film_camera_set_zoom(&cam, 1) == FILM_OK);
    unsigned previous_epoch = cam.raw_epoch;
    assert(film_camera_configure_native_ae(&cam, -5, full) == FILM_OK);
    assert(cam.raw_epoch != previous_epoch && registers[0xa24f] == 42 && observed_window.width == 640);
    for (unsigned i = 0; i < 8; ++i) {
        assert(film_camera_raw_shutter_readiness(source, &cam) == FILM_SHUTTER_PREPARING);
        assert(film_camera_raw_shutter_check(source, &cam) == FILM_STATE);
        assert(film_camera_preview_access(&cam) == FILM_OK);
    }
    assert(!receives && !closes);
    FilmRawPreparation pending = cam.raw_preparation;
    cam.raw_preparation = (FilmRawPreparation){
        .state = FILM_RAW_READY, .epoch = previous_epoch, .status = FILM_OK};
    assert(film_camera_raw_shutter_check(source, &cam) == FILM_STATE);
    cam.raw_preparation = pending;
    registers[0x3006] = 487;
    registers[0x3008] = 647;
    registers[0x3040] = 0x25;
    fail_register_address = 0x300a;
    assert(film_camera_prepare_raw(&cam, NULL) == FILM_DEVICE);
    assert(film_camera_raw_shutter_readiness(source, &cam) == FILM_SHUTTER_RETRYABLE);
    assert(film_camera_raw_shutter_check(source, &cam) == FILM_STATE);
    assert(film_camera_preview_access(&cam) == FILM_OK);
    assert(film_camera_raw_shutter_check(source, NULL) == FILM_INVALID);
    assert(film_camera_raw_shutter_check(NULL, NULL) == FILM_STATE);
    assert(film_camera_raw_shutter_check("film-camera-shutter-worker/v1", NULL) == FILM_STATE);
    assert(film_camera_raw_shutter_readiness("scheduler_decision:admitted", &cam) == FILM_SHUTTER_INVALID);
    fail_register_address = 0;
    assert(film_camera_prepare_raw(&cam, NULL) == FILM_DEVICE); /* No automatic repeat. */
    assert(film_camera_request_raw_reprepare(&cam) == FILM_OK);
    assert(film_camera_request_raw_reprepare(&cam) == FILM_STATE);
    assert(film_camera_prepare_raw(&cam, NULL) == FILM_OK);
    assert(film_camera_raw_shutter_check(source, &cam) == FILM_OK);
    assert(film_camera_raw_shutter_check("film-camera-shutter-worker/v1", &cam) == FILM_STATE);
    assert(film_camera_raw_shutter_check(NULL, &cam) == FILM_STATE);
    assert(film_camera_raw_shutter_readiness(source, &cam) == FILM_SHUTTER_READY);
    assert(!receives && !closes);
    fclose(trace);
}

static void manual_raw_session(void)
{
    FilmCamera cam = reset();
    raw_owner = &cam;
    cam.transfer = 5120;
    registers[0x3006] = 487;
    registers[0x3008] = 647;
    registers[0x3040] = 0x25;
    assert(film_camera_select_exposure_mode(&cam, FILM_EXPOSURE_MANUAL, 0,
                                           film_ae_region_default(), NULL) == FILM_OK);
    for (unsigned i = 0; i < FILM_HW_NORMALIZE + FILM_HW_GAIN_SETTLE; ++i)
        assert(film_camera_progress_manual_exposure(&cam) == FILM_OK);
    assert(film_camera_prepare_raw(&cam, NULL) == FILM_OK);
    atomic_store(&cam.shutter_phase, FILM_SHUTTER_ACQUIRING);
    FilmFrame frame = {0};
    FilmRawCaptureResult result = film_camera_capture_raw(&cam, &frame, NULL);
    assert(result.raw_valid && result.camera_outcome == FILM_RAW_CAMERA_RESTORED);
    assert(receives == 3 && raw_receives == 1 && !closes);
    assert(!memcmp(frame.shot_wb,(uint8_t[3]){0},3));
    assert(register_session_open && register_opens == 1 && !register_closes && !nested_register_attempts);
    assert(film_camera_verify_manual_capture(&cam) == FILM_OK);
    film_frame_free(&frame);
    film_camera_close(&cam);
    assert(register_closes == 1 && !register_session_open);
}

static void lock_shutter(bool drift,bool timeout)
{
    FilmCamera cam=reset();
    raw_owner=&cam;
    cam.transfer=5120;
    registers[0x3006]=487;registers[0x3008]=647;registers[0x3040]=0x25;
    registers[0x3012]=120;registers[0xa102]=15;
    for(int i=0;i<4;i++)registers[0x3056+i*2]=531+2*i;
    FilmAeRegion full=film_ae_region_default();
    assert(film_camera_select_exposure_mode(&cam,FILM_EXPOSURE_NATIVE_AE,0,full,NULL)==FILM_OK);
    assert(film_camera_set_ael(&cam,true,full)==FILM_OK&&cam.ae_locked&&!service_ae&&service_awb);
    assert(film_camera_configure_native_ae(&cam,1,full)==FILM_STATE);
    assert(film_camera_prepare_raw(&cam,NULL)==FILM_OK);
    if(drift)registers[0x3012]++;
    fail_raw_wait=timeout;
    atomic_store(&cam.shutter_phase,FILM_SHUTTER_ACQUIRING);
    FilmFrame frame={0};
    FilmRawCaptureResult result=film_camera_capture_raw(&cam,&frame,NULL);
    assert(result.raw_valid==(!drift&&!timeout));
    assert(!register_session_open&&!nested_register_attempts);
    if(drift){assert(!cam.initialized&&!receives);return;}
    assert(cam.initialized&&cam.ae_locked&&!service_ae&&service_awb);
    atomic_store(&cam.shutter_phase,FILM_SHUTTER_IDLE);
    assert(film_camera_set_ael(&cam,false,film_ae_metering_region(FILM_AE_CENTER))==FILM_OK);
    assert(!cam.ae_locked&&service_ae&&observed_window.width==160);
    film_frame_free(&frame);
    film_camera_close(&cam);
}

int main(void)
{
    lock_shutter(false,false);
    lock_shutter(true,false);
    lock_shutter(false,true);
    native_effective_target_drift();
    native();
    manual();
    manual_raw_session();
    rapid_switches();
    assert(film_camera_shutter_intent(false, true, false) == FILM_SHUTTER_DNG);
    assert(film_camera_shutter_intent(false, false, true) == FILM_SHUTTER_DNG);
    assert(film_camera_shutter_intent(true, false, false) == FILM_SHUTTER_DNG);
    assert(film_camera_shutter_intent(true, true, false) == FILM_SHUTTER_SHOT_REFERENCE);
    assert(film_camera_shutter_intent(true, false, true) == FILM_SHUTTER_GRAY_PAIR);
    FILE *bad_log = fopen("/dev/null", "r");
    assert(bad_log);
    shutter(false, false, false, 1, bad_log);
    assert(ferror(bad_log));
    fclose(bad_log);
    shutter(false, false, false, 2, NULL);
    ccm_case=CCM_DRIFT;shutter(false,false,false,1,NULL);
    ccm_case=CCM_REFERENCE;shutter(false,false,false,1,NULL);
    ccm_case=CCM_ERROR;shutter(false,false,false,1,NULL);
    ccm_case=CCM_GOOD;
    wb_drift=true;
    shutter(false, false, false, 1, NULL);
    wb_drift=false;
    wb_read_error=true;
    shutter(false, false, false, 1, NULL);
    wb_read_error=false;
    shutter(true, false, false, 2, NULL);
    shutter(false, true, false, 1, NULL);
    shutter(false, false, true, 2, NULL);
    unsafe_stop();
    FilmCamera cam = reset();
    bool received = false;
    wait_result = 1; /* libctru can return a positive timeout. */
    assert((Result)film_camera_receive_wait(&cam, 9, NULL, &received) < 0);
    assert(!received && finished_reads == 0);
    wait_result = 0;
    assert(film_camera_receive_wait(&cam, 9, NULL, &received) == 0 && received && finished_reads == 1);
    puts("PASS Native AE hardware target, DMA-safe metering and restore, manual seed and gain hold, strict event completion");
    puts("PASS rapid 2x/manual/native/ROI transitions, unsettled and stale-epoch shutter rejection, preview access");
    puts("PASS first RAW only, native restoration before receive, shutter ownership through save, DNG-only and independent restore failure");
    puts("PASS Native owns one cam:c session through RAW restore and Manual borrows its existing session through prepare, shot and restore");
}
