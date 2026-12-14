#include "platform_camera.h"
#include "raw_capture.h"
#include <3ds.h>
#include <string.h>
#include <time.h>

#ifndef FILM_CAMERA_VERBOSE
#define FILM_CAMERA_VERBOSE 0
#endif

typedef struct {int16_t ccm_before[9];uint8_t wb_before[3];FilmCamera *sensor_owner;FilmRegisterTransport *reg;uint8_t *dma;FILE *log;bool unsafe,saved_ae,saved_awb;FilmFrame *out;uint64_t raw_arm_tick,raw_valid_tick;} RawCamera;

static FilmStatus use_register_session(RawCamera *raw, FilmRegisterTransport *owned)
{
    /* The firmware allows one cam:c session. Manual already owns that slot. */
    FilmCamera *cam = raw->sensor_owner;
    if (cam->exposure_mode == FILM_EXPOSURE_MANUAL) {
        raw->reg = &cam->exposure_transport;
        return raw->reg->register_handle ? FILM_OK : FILM_STATE;
    }
    raw->reg = owned;
    return film_camera_open_register_session(owned);
}

static FilmStatus access(RawCamera *c,bool writing,bool mcu,uint16_t a,uint16_t *v)
{if(atomic_load(&c->sensor_owner->debug_mode)&&c->log){fprintf(c->log,"RAW begin %s %s %04x\n",writing?"write":"read",mcu?"mcu":"reg",a);fflush(c->log);}
 FilmStatus s=film_register_access(c->reg,writing,mcu,a,v);if(c->log&&(FILM_CAMERA_VERBOSE||atomic_load(&c->sensor_owner->debug_mode)||s!=FILM_OK))fprintf(c->log,"RAW %s %s %04x %04x %s\n",writing?"write":"read",mcu?"mcu":"reg",a,*v,film_status_name(s));return s;}
static FilmStatus read_reg(void *ctx,bool mcu,uint16_t a,uint16_t *v){*v=0;return access(ctx,false,mcu,a,v);}
static FilmStatus write_reg(void *ctx,bool mcu,uint16_t a,uint16_t v){return access(ctx,true,mcu,a,&v);}
static Result getter(RawCamera *c,unsigned command,unsigned argument,bool *value)
{return film_camera_read_bool(command,argument,value,atomic_load(&c->sensor_owner->debug_mode)?c->log:NULL);}
static void step(RawCamera *c,const char *name)
{if(c->log&&atomic_load(&c->sensor_owner->debug_mode)){fprintf(c->log,"RAW step=%s begin\n",name);fflush(c->log);}}
static FilmStatus idle(void *ctx)
{
    RawCamera *c = ctx;
    FilmCamera *camera = c->sensor_owner;
    if (c->unsafe) return FILM_DEVICE;
    if (camera->dma_safe && !camera->streaming) return FILM_OK;
    Result rc = film_camera_stop_port(PORT_CAM1,
        atomic_load(&camera->debug_mode) ? c->log : NULL, &camera->dma_safe);
    c->unsafe = R_FAILED(rc) || !camera->dma_safe;
    if (c->unsafe) camera->last_result = rc;
    if (!c->unsafe) camera->streaming = false;
    else if (c->log)
        fprintf(c->log,"RAW stop error result=%08lx dma_safe=%u\n",(unsigned long)rc,camera->dma_safe);
    return c->unsafe ? FILM_DEVICE : FILM_OK;
}
static FilmStatus auto_state(RawCamera *c,bool ae_target,bool awb_target)
{
    bool ae=!ae_target,awb=!awb_target;
    Result rc=getter(c,0x1a,SELECT_OUT1,&ae);
    if(R_SUCCEEDED(rc))rc=getter(c,0x1c,SELECT_OUT1,&awb);
    if(R_SUCCEEDED(rc)&&ae!=ae_target)rc=CAMU_SetAutoExposure(SELECT_OUT1,ae_target);
    if(R_SUCCEEDED(rc)&&awb!=awb_target)rc=CAMU_SetAutoWhiteBalance(SELECT_OUT1,awb_target);
    if(R_SUCCEEDED(rc))rc=getter(c,0x1a,SELECT_OUT1,&ae);
    if(R_SUCCEEDED(rc))rc=getter(c,0x1c,SELECT_OUT1,&awb);
    if(c->log&&(R_FAILED(rc)||ae!=ae_target||awb!=awb_target||atomic_load(&c->sensor_owner->debug_mode)))fprintf(c->log,"RAW auto target_ae=%u target_awb=%u ae=%u awb=%u result=%08lx\n",ae_target,awb_target,ae,awb,(unsigned long)rc);
    return R_SUCCEEDED(rc)&&ae==ae_target&&awb==awb_target?FILM_OK:FILM_DEVICE;
}
static bool read_shot_wb(RawCamera *c,uint8_t gains[3])
{
    static const uint16_t addresses[3]=FILM_CAPTURE_WB_REGISTERS;
    if(!c->saved_awb||c->sensor_owner->exposure_mode!=FILM_EXPOSURE_NATIVE_AE||
       c->sensor_owner->streaming||!c->sensor_owner->dma_safe)return false;
    for(unsigned i=0;i<3;i++){
        uint16_t value;
        if(read_reg(c,true,addresses[i],&value)!=FILM_OK||value>255)return false;
        gains[i]=(uint8_t)value;
    }
    return film_shot_wb_valid(gains);
}
/* Only the first nine MCU words form the matrix. The next two are not
 * coefficients. A successful byte read of FF is data, never an error code. */
static bool read_shot_ccm(RawCamera *c,int16_t words[9])
{
    int16_t candidate[9];
    for(unsigned i=0;i<9;i++){
        uint16_t hi,lo;
        unsigned a=FILM_CAPTURE_CCM_BASE+2*i;
        if(read_reg(c,true,a,&hi)!=FILM_OK||hi>255||
           read_reg(c,true,a+1,&lo)!=FILM_OK||lo>255)return false;
        int code=256*hi+lo;
        candidate[i]=(int16_t)(code>=32768?code-65536:code);
    }
    uint16_t ref;
    if(read_reg(c,true,FILM_CAPTURE_CCM_REFERENCE,&ref)!=FILM_OK||
       ref!=(uint16_t)candidate[0]||!film_shot_ccm_valid(candidate))return false;
    memcpy(words,candidate,sizeof candidate);
    return true;
}

static FilmStatus lock(void *ctx)
{
    RawCamera *c=ctx;
    uint8_t gains[3];
    if(read_shot_wb(c,gains)){
        memcpy(c->wb_before,gains,sizeof gains);
        read_shot_ccm(c,c->ccm_before);
    }
    return auto_state(c,false,false);
}
static FilmStatus restore_auto(void *ctx)
{
    RawCamera *c = ctx;
    FilmStatus status = auto_state(c, c->saved_ae, c->saved_awb);
    /* The transaction still owns cam:c through RAW and recovery readback. */
    if (status == FILM_OK && c->saved_ae) status = film_camera_restore_native_ae(c->sensor_owner, c->reg);
    if(status==FILM_OK && c->sensor_owner->ae_locked)
        status=film_camera_check_ael(c->sensor_owner,c->reg);
    return status;
}
static void trace(void *ctx,const char *phase,uint16_t a,uint16_t expected,uint16_t actual,FilmStatus s)
{RawCamera *c=ctx;
 if (!strcmp(phase,"raw_valid")) c->raw_valid_tick = svcGetSystemTick();
 static const char *const names[]={"preconditions","lock_auto","native_gate","raw_switch","raw_settle","raw_retain","restore"};
 for(unsigned i=0;i<7;++i)if(!strcmp(phase,names[i]))atomic_store(&c->sensor_owner->capture_phase,i+1);
 if(c->log&&(s!=FILM_OK||atomic_load(&c->sensor_owner->debug_mode)))fprintf(c->log,"RAW phase=%s address=%04x expected=%04x observed=%04x status=%s\n",phase,a,expected,actual,film_status_name(s));if(c->log&&(s!=FILM_OK||atomic_load(&c->sensor_owner->debug_mode)))fflush(c->log);}
static FilmStatus frame(void *ctx,bool retain,bool raw)
{
    RawCamera *c=ctx;FilmStatus s=idle(c);if(s!=FILM_OK)return s;
    memset(c->dma,0x5a,(FILM_CAPTURE_RAW_BYTES + FILM_CAPTURE_DMA_GUARD));Handle complete=0;
    step(c,"flush");Result rc=GSPGPU_FlushDataCache(c->dma,(FILM_CAPTURE_RAW_BYTES + FILM_CAPTURE_DMA_GUARD));
    const char *stage="flush";uint64_t frame_started=0;
    if (R_SUCCEEDED(rc)) {
        stage = "set_receiving";
        step(c, stage);
        c->sensor_owner->dma_safe = false;
        if (raw) c->raw_arm_tick = svcGetSystemTick();
        rc = CAMU_SetReceiving(&complete, c->dma, PORT_CAM1, FILM_CAPTURE_RAW_BYTES, FILM_CAPTURE_TRANSFER_UNIT);
    }
    if (R_SUCCEEDED(rc)) {
        stage = "start";
        step(c, stage);
        frame_started = (uint64_t)time(NULL);
        rc = CAMU_StartCapture(PORT_CAM1);
        c->sensor_owner->streaming = R_SUCCEEDED(rc);
    }
    bool finished=false;
    if(R_SUCCEEDED(rc)){stage="wait_finished";step(c,stage);rc=film_camera_receive_wait(c->sensor_owner,complete,atomic_load(&c->sensor_owner->debug_mode)?c->log:NULL,&finished);}
    if(c->log&&(R_FAILED(rc)||!finished||atomic_load(&c->sensor_owner->debug_mode)))fprintf(c->log,"RAW receive stage=%s raw=%u retain=%u result=%08lx finished=%u\n",stage,raw,retain,(unsigned long)rc,finished);
    s=idle(c);if(complete)svcCloseHandle(complete);
    if(R_FAILED(rc)||!finished||s!=FILM_OK)return FILM_DEVICE;
    if(R_FAILED(GSPGPU_InvalidateDataCache(c->dma,(FILM_CAPTURE_RAW_BYTES + FILM_CAPTURE_DMA_GUARD))))return FILM_DEVICE;
    for(unsigned i=FILM_CAPTURE_RAW_BYTES;i<(FILM_CAPTURE_RAW_BYTES + FILM_CAPTURE_DMA_GUARD);++i)if(c->dma[i]!=0x5a)return FILM_CORRUPT;
    if(raw)for(unsigned i=1;i<FILM_CAPTURE_RAW_BYTES;i+=2)if(c->dma[i]>3)return FILM_CORRUPT;
    if(c->log&&atomic_load(&c->sensor_owner->debug_mode))fprintf(c->log,"RAW frame raw=%u retained=%u complete=1 idle=1 guard=1\n",raw,retain);
    if(retain){FilmFrame *out=c->out;
        if(!raw)return FILM_STATE;
        if(!out)return FILM_INVALID;
        uint8_t after[3];
        if(c->wb_before[1]&&read_shot_wb(c,after)&&!memcmp(after,c->wb_before,sizeof after)){
            memcpy(out->shot_wb,after,sizeof after);
            int16_t matrix[9];
            if(c->ccm_before[0]&&read_shot_ccm(c,matrix)&&!memcmp(matrix,c->ccm_before,sizeof matrix))
                memcpy(out->shot_ccm,matrix,sizeof matrix);
        }
        s=film_image_alloc(&out->source,FILM_CAPTURE_RAW_WIDTH,FILM_CAPTURE_RAW_HEIGHT,FILM_RAW10_RGGB);
        if(s==FILM_OK){memcpy(out->source.pixels,c->dma,FILM_CAPTURE_RAW_BYTES);out->captured_at=frame_started;}}
    return s;
}
FilmStatus film_camera_prepare_raw(FilmCamera *camera, FILE *local_trace)
{
    if (!camera || !camera->initialized || camera->sensor != FILM_CAMERA_REAR1) return FILM_UNSUPPORTED;
    if (!camera->raw_epoch) film_camera_raw_invalidate(camera);
    FilmRawPreparation *prepared = &camera->raw_preparation;
    if (prepared->state != FILM_RAW_UNPREPARED) return prepared->status;
    *prepared = (FilmRawPreparation){.state=FILM_RAW_PREPARING, .epoch=camera->raw_epoch, .status=FILM_STATE};

    bool manual = camera->exposure_mode == FILM_EXPOSURE_MANUAL;
    FilmStatus status = FILM_OK;
    if (manual) {
        status = camera->exposure.step < FILM_HW_MIN || camera->exposure.step > FILM_HW_MAX ?
            FILM_STATE : film_camera_verify_manual_capture(camera);
        if (status != FILM_OK) prepared->state = FILM_RAW_LOST;
    }
    FilmRegisterTransport owned = {0};
    RawCamera raw = {.sensor_owner=camera, .log=local_trace};
    if (status == FILM_OK) {
        status = use_register_session(&raw, &owned);
        if (status != FILM_OK) prepared->state = status == FILM_DEVICE ? FILM_RAW_RETRYABLE : FILM_RAW_LOST;
        camera->last_result = raw.reg->native_result;
    }
    if (status == FILM_OK) {
        status = film_raw_capture_prepare("film-camera-raw-prepare/v1",
            (FilmRawCaptureIo){.context=&raw,.read=read_reg,.trace=trace},camera->raw_epoch,prepared);
        camera->last_result = raw.reg->native_result;
    }
    if (status == FILM_OK && manual) {
        unsigned step = (unsigned)(camera->exposure.step-FILM_HW_MIN);
        prepared->prepared_manual = true;
        prepared->prepared_exposure[0] = film_hw_coarse[step];
        for (unsigned i = 1; i < 5; ++i) prepared->prepared_exposure[i] = film_hw_core[step];
    }
    film_register_close(&owned);
    prepared->status = status;
    if (local_trace) {
        fprintf(local_trace, "source=film-camera-raw-prepare/v1 epoch=%lu state=%u status=%s result=%08lx\n",
            (unsigned long)camera->raw_epoch, prepared->state, film_status_name(status),
            (unsigned long)camera->last_result);
        fflush(local_trace);
    }
    return status;
}

static void lose_camera(FilmRawCaptureResult *result, FilmStatus status)
{
    result->camera_outcome = FILM_RAW_CAMERA_LOST;
    result->restore_status = status;
}

static void entry_failure(RawCamera *raw, FilmStatus status, const char *stage)
{
    if (raw->log)
        fprintf(raw->log, "RAW entry stage=%s status=%s result=%08lx\n",
            stage, film_status_name(status), (unsigned long)raw->sensor_owner->last_result);
}

FilmRawCaptureResult film_camera_capture_raw(FilmCamera *camera, FilmFrame *out, FILE *local_trace)
{
    FilmRawCaptureResult result = {.capture_status=FILM_INVALID};
    if (!camera || !out || out->source.pixels) return result;
    memset(out->exposure_words,0,sizeof out->exposure_words);
    memset(out->shot_wb,0,sizeof out->shot_wb);
    memset(out->shot_ccm,0,sizeof out->shot_ccm);
    result.capture_status = film_camera_raw_shutter_check("film-camera-shutter-raw/v1", camera);
    if (result.capture_status != FILM_OK) return result;

    FilmRawPreparation prepared = camera->raw_preparation;
    unsigned preview_zoom = camera->zoom;
    FilmRegisterTransport owned = {0};
    RawCamera raw = {.sensor_owner=camera, .log=local_trace, .out=out};

    FilmStatus status = film_camera_preview_stop(camera);
    if (status != FILM_OK) {
        entry_failure(&raw, status, "preview_stop");
        result.capture_status = status;
        lose_camera(&result, status);
        goto finish;
    }
    status = film_camera_set_zoom(camera, 1);
    /* The CAM service's VGA unit is negotiated by set_zoom. Only the
     * registered REAR1 RAW geometry and verified transfer size are usable. */
    if (status != FILM_OK || camera->transfer != FILM_CAPTURE_TRANSFER_UNIT) {
        if (status == FILM_OK) status = FILM_STATE;
        entry_failure(&raw, status, "VGA_transfer");
        if (!camera->initialized || status == FILM_STATE) lose_camera(&result, status);
        result.capture_status = status;
        goto finish;
    }

    bool manual = camera->exposure_mode == FILM_EXPOSURE_MANUAL;
    status = use_register_session(&raw, &owned);
    const char *verify_stage = "register_open";
    if (status == FILM_OK) {
        verify_stage = manual ? "manual_gain_readback" : "native_target_readback";
        status = camera->ae_locked ? film_camera_check_ael(camera,raw.reg) :
            manual ? film_camera_verify_manual_capture(camera) : film_camera_verify_native_ae(camera, raw.reg);
    } else camera->last_result = raw.reg->native_result;
    if (status != FILM_OK) {
        entry_failure(&raw, status, verify_stage);
        result.capture_status = status;
        if (manual || status != FILM_DEVICE) lose_camera(&result, status);
        else {
            camera->raw_preparation.state = FILM_RAW_RETRYABLE;
            camera->raw_preparation.status = status;
        }
        goto finish;
    }
    Result rc = getter(&raw, 0x1a, SELECT_OUT1, &raw.saved_ae);
    if (R_SUCCEEDED(rc)) rc = getter(&raw, 0x1c, SELECT_OUT1, &raw.saved_awb);
    if (R_FAILED(rc) || raw.saved_ae != (!manual && !camera->ae_locked)) {
        status = R_FAILED(rc) ? FILM_DEVICE : FILM_STATE;
        camera->last_result = rc;
        entry_failure(&raw, status, "automation_snapshot");
        result.capture_status = status;
        if (status == FILM_STATE) lose_camera(&result, status);
        goto finish;
    }
    raw.dma = linearMemAlign((FILM_CAPTURE_RAW_BYTES + FILM_CAPTURE_DMA_GUARD), 0x80);
    if (!raw.dma) {
        result.capture_status = FILM_NOMEM;
        goto finish;
    }
    film_raw_capture_transaction_result("film-camera-raw-capture/v1",
        (FilmRawCaptureIo){&raw,read_reg,write_reg,lock,frame,idle,restore_auto,trace},
        &prepared,camera->raw_epoch,&result);
    if(camera->ae_locked && result.camera_outcome==FILM_RAW_CAMERA_RESTORED){
        FilmStatus held=film_camera_check_ael(camera,raw.reg);
        if(held!=FILM_OK)lose_camera(&result,held);
    }
    if (result.manual_drift) {
        camera->exposure.ready = false;
        camera->exposure.failed = true;
        camera->raw_preparation.state = FILM_RAW_LOST;
        camera->raw_preparation.status = FILM_STATE;
    }

finish:
    film_register_close(&owned);
    /* The core finished its receive/stop pairs. A failed proof authorizes
     * neither another stop nor register recovery outside that transaction. */
    result.dma_quarantined = raw.unsafe || !camera->dma_safe;
    if (result.dma_quarantined && result.camera_outcome != FILM_RAW_CAMERA_LOST)
        lose_camera(&result, FILM_DEVICE);
    if (result.camera_outcome != FILM_RAW_CAMERA_LOST && camera->zoom != preview_zoom) {
        status = film_camera_set_zoom(camera, preview_zoom);
        if (status != FILM_OK) {
            entry_failure(&raw, status, "restore_preview_zoom");
            lose_camera(&result, status);
        }
    }
    if (result.camera_outcome == FILM_RAW_CAMERA_LOST && camera->initialized)
        film_camera_abandon(camera);
    result.raw_arm_tick = raw.raw_arm_tick;
    result.raw_valid_tick = raw.raw_valid_tick;
    result.camera_done_tick = svcGetSystemTick();
    if (raw.dma && !raw.unsafe) linearFree(raw.dma);
    if (!result.raw_valid) {
        memset(out->shot_wb,0,sizeof out->shot_wb);
        memset(out->shot_ccm,0,sizeof out->shot_ccm);
        film_image_free(&out->source);
    }
    else {
        memcpy(out->exposure_words,result.exposure_words,sizeof out->exposure_words);
        out->camera = FILM_CAMERA_REAR1;
        out->iso = out->exposure_us = 0;
    }
    if (local_trace) {
        fprintf(local_trace, "source=film-camera-raw-capture/v1 capture_status=%s restore_status=%s "
            "raw_received=%u raw_valid=%u camera_outcome=%u dma_quarantined=%u manual_drift=%u\n",
            film_status_name(result.capture_status), film_status_name(result.restore_status),
            result.raw_received, result.raw_valid, result.camera_outcome, result.dma_quarantined, result.manual_drift);
        fflush(local_trace);
    }
    return result;
}
