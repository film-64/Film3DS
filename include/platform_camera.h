#ifndef FILM_PLATFORM_CAMERA_H
#define FILM_PLATFORM_CAMERA_H
#include "film.h"
#include "ae_region.h"
#include <stdatomic.h>
#include "film_runtime_contract.h"
#include "hardware_exposure.h"
#include "hardware_transport.h"
#include "raw_capture.h"

typedef enum { FILM_CAMERA_REAR1 = 1, FILM_CAMERA_REAR2, FILM_CAMERA_FRONT } FilmSensor;
typedef enum {
    FILM_CAM_EXPOSURE, FILM_CAM_EXPOSURE_MODE, FILM_CAM_EV_COMP, FILM_CAM_WB,
    FILM_CAM_CONTRAST, FILM_CAM_SATURATION, FILM_CAM_SHARPNESS, FILM_CAM_CONTROL_COUNT
} FilmCameraControl;
typedef enum { FILM_METER_MANUAL, FILM_METER_AVERAGE, FILM_METER_CENTER } FilmMeterMode;
typedef enum { FILM_EXPOSURE_NATIVE_AE,FILM_EXPOSURE_MANUAL } FilmExposureMode;
typedef enum { FILM_SHUTTER_IDLE, FILM_SHUTTER_ACQUIRING, FILM_SHUTTER_SAVING, FILM_SHUTTER_DONE } FilmShutterPhase;
typedef enum { FILM_SHUTTER_DNG, FILM_SHUTTER_SHOT_REFERENCE, FILM_SHUTTER_GRAY_PAIR, FILM_SHUTTER_DR } FilmShutterIntent;
typedef enum {
    FILM_SHUTTER_INVALID, FILM_SHUTTER_CAMERA_OFF, FILM_SHUTTER_UNSUPPORTED,
    FILM_SHUTTER_SETTLING, FILM_SHUTTER_PREPARING, FILM_SHUTTER_RETRYABLE, FILM_SHUTTER_FAILED, FILM_SHUTTER_READY
} FilmShutterReadiness;
enum { FILM_EXPOSURE_MIN = FILM_NATIVE_EXPOSURE_MIN,
       FILM_EXPOSURE_MAX = FILM_NATIVE_EXPOSURE_MAX,
       FILM_MANUAL_EXPOSURE_MIN = FILM_HW_MIN,
       FILM_MANUAL_EXPOSURE_MAX = FILM_HW_MAX };
enum { FILM_SHARPNESS_MIN = -2, FILM_SHARPNESS_MAX = 2 };
#define FILM_METER_TOLERANCE_EV .25f

typedef struct {
    bool initialized;
    bool streaming;
    bool dma_safe;
    FilmSensor sensor;
    unsigned port;
    unsigned transfer, zoom;
    FilmPixelFormat format;
    uint32_t last_result;
    const char *preview_stage;
    uint8_t *preview_dma[2];
    uint32_t preview_event;
    uint64_t preview_deadline;
    unsigned preview_pending;
    bool preview_ready;
    bool preview_signaled;
    FilmHardwareExposure exposure;
    FilmRegisterTransport exposure_transport;
    FILE *exposure_trace;
    FILE *runtime_log;
    bool exposure_requested;
    FilmExposureMode exposure_mode;
    FilmAeRegion ae_window;
    bool ae_window_applied;
    int native_ae_level;
    bool ae_locked;
    uint16_t held_exposure[7];
    atomic_bool debug_mode;
    atomic_uint capture_phase;
    atomic_uint shutter_phase;
    FilmRawPreparation raw_preparation;
    uint32_t raw_epoch;
} FilmCamera;

typedef struct {
    unsigned setup_us, arm_us, wait_us, finish_us, total_us;
} FilmCaptureTiming;

typedef struct {
    bool exposure, white_balance;
    uint32_t exposure_result, white_balance_result;
} FilmCameraAutoState;

enum { FILM_STABILITY_WINDOW = 4 };
typedef struct { unsigned median; double cb, cr; float metered_luma; } FilmCameraColorStats;
typedef struct {
    FilmCameraColorStats samples[FILM_STABILITY_WINDOW];
    unsigned count, next;
    float preview_linear[3]; /* p10/p50/p90 native preview, linear luminance */
    bool preview_valid;
} FilmCameraStability;
typedef struct {
    unsigned y_span;
    double cb_span, cr_span;
    bool ready, exposure, white_balance, metering;
} FilmCameraStabilityResult;
typedef struct { float luma, highlights; } FilmMeterReading;
typedef struct {
    FilmMeterReading reference;
    int previous_step;
    bool has_previous, hold;
} FilmExposureMeter;

void film_camera_stability_push(FilmCameraStability *window, FilmCameraColorStats sample);
FilmMeterReading film_camera_sample_preview(FilmCameraStability *window, const FilmImage *image,
                                            FilmYuv yuv, FilmAspect aspect, FilmMeterMode mode);
FilmCameraStabilityResult film_camera_stability_read(const FilmCameraStability *window);
float film_camera_meter_error_ev(FilmMeterReading sample, int ev_thirds);
int film_camera_meter_step(FilmExposureMeter *meter, int step, FilmMeterReading sample, int ev_thirds);

enum {FILM_CAPTURE_VERIFY,FILM_CAPTURE_PRECONDITIONS,FILM_CAPTURE_LOCK,FILM_CAPTURE_NATIVE,FILM_CAPTURE_SWITCH,FILM_CAPTURE_SETTLE,FILM_CAPTURE_RETAIN,FILM_CAPTURE_RESTORE};
uint32_t film_camera_receive_wait(FilmCamera *,uint32_t event,FILE *trace,bool *received);
uint32_t film_camera_stop_port(unsigned port,FILE *log,bool *dma_safe);
uint32_t film_camera_read_bool(unsigned command,unsigned argument,bool *value,FILE *log);
FilmStatus film_camera_open(FilmCamera *camera, FilmPixelFormat format, FilmSensor sensor);
FilmStatus film_camera_capture_diagnostic(const char *source,FilmCamera *camera,FilmFrame *frame);
FilmShutterIntent film_camera_shutter_intent(bool select, bool accept, bool right_trigger);
FilmStatus film_camera_preview_access(const FilmCamera *);
FilmShutterReadiness film_camera_raw_shutter_readiness(const char *source, const FilmCamera *camera);
FilmStatus film_camera_raw_shutter_check(const char *source,const FilmCamera *camera);
void film_camera_raw_invalidate(FilmCamera *);
FilmStatus film_camera_prepare_raw(FilmCamera *,FILE *);
FilmStatus film_camera_request_raw_reprepare(FilmCamera *);
FilmRawCaptureResult film_camera_capture_raw(FilmCamera *, FilmFrame *, FILE *);
FilmStatus film_camera_measure(FilmCamera *camera, FilmFrame *frame, bool keep_stream, FilmCaptureTiming *timing);
FilmStatus film_camera_receive(FilmCamera *camera, FilmImage *linear, bool keep_stream, FilmCaptureTiming *timing);
FilmStatus film_camera_request_30fps(FilmCamera *camera);
FilmStatus film_camera_request_15fps(FilmCamera *camera);
FilmStatus film_camera_enable_manual_exposure(FilmCamera *camera, FILE *local_trace);
FilmStatus film_camera_select_exposure_mode(FilmCamera *, FilmExposureMode, int, FilmAeRegion, FILE *);
FilmStatus film_camera_configure_native_ae(FilmCamera *, int, FilmAeRegion);
FilmStatus film_camera_open_register_session(FilmRegisterTransport *);
FilmStatus film_camera_restore_native_ae(FilmCamera *, FilmRegisterTransport *);
FilmStatus film_camera_set_ael(FilmCamera *,bool,FilmAeRegion);
FilmStatus film_camera_check_ael(FilmCamera *,FilmRegisterTransport *);
FilmStatus film_camera_verify_native_ae(FilmCamera *, FilmRegisterTransport *);
FilmStatus film_camera_progress_manual_exposure(FilmCamera *camera);
FilmStatus film_camera_verify_manual_capture(FilmCamera *camera);
void film_camera_close_manual_exposure(FilmCamera *camera);
FilmStatus film_camera_yuv_matrix(FilmCamera *camera, FilmYuv *matrix);
FilmStatus film_camera_set_control(FilmCamera *camera, FilmCameraControl control, int value);
FilmCameraAutoState film_camera_auto_state(const FilmCamera *camera);
FilmStatus film_camera_set_zoom(FilmCamera *camera, unsigned zoom);
void film_camera_log_calibration(FILE *log);
FilmStatus film_camera_preview_start(FilmCamera *camera);
FilmStatus film_camera_preview_poll(FilmCamera *camera, FilmImage *image);
FilmStatus film_camera_preview_stop(FilmCamera *camera);
void film_camera_close(FilmCamera *camera);
void film_camera_abandon(FilmCamera *camera);
FilmStatus film_y2r_transfer(const FilmImage *linear_yuyv, FilmYuv matrix, unsigned transfer_lines,
                             FilmImage *linear_bgr, uint32_t *result);
FilmStatus film_y2r_convert(const FilmImage *image, FilmYuv matrix, unsigned transfer_lines,
                            FilmImage *out, uint32_t *result);
#endif
