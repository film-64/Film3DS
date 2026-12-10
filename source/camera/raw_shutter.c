#include "platform_camera.h"
FilmShutterIntent film_camera_shutter_intent(bool select, bool accept, bool right_trigger)
{
    if (select && right_trigger) return FILM_SHUTTER_GRAY_PAIR;
    if (select && accept) return FILM_SHUTTER_SHOT_REFERENCE;
    return FILM_SHUTTER_DNG;
}

FilmStatus film_camera_preview_access(const FilmCamera *camera)
{
    if (!film_runtime_source_valid("film-camera-shutter-worker/v1") ||
        !camera || atomic_load(&camera->shutter_phase) != FILM_SHUTTER_IDLE ||
        !camera->initialized) return FILM_STATE;
    return FILM_OK;
}

void film_camera_raw_invalidate(FilmCamera *camera)
{
    if(!camera)return;
    if(!++camera->raw_epoch)++camera->raw_epoch;
    camera->raw_preparation=(FilmRawPreparation){.epoch=camera->raw_epoch,.status=FILM_STATE};
}
FilmStatus film_camera_request_raw_reprepare(FilmCamera *camera)
{
    if (!film_runtime_source_valid("film-camera-raw-reprepare/v1") ||
        film_camera_preview_access(camera) != FILM_OK ||
        camera->sensor != FILM_CAMERA_REAR1 || camera->raw_preparation.epoch != camera->raw_epoch ||
        camera->raw_preparation.state != FILM_RAW_RETRYABLE) return FILM_STATE;
    film_camera_raw_invalidate(camera);
    return FILM_OK;
}

FilmShutterReadiness film_camera_raw_shutter_readiness(const char *source, const FilmCamera *camera)
{
    if (!source || strcmp(source, "film-camera-shutter-raw/v1") || !film_runtime_source_valid(source) ||
        !camera) return FILM_SHUTTER_INVALID;
    if (!camera->initialized) return FILM_SHUTTER_CAMERA_OFF;
    if (camera->sensor != FILM_CAMERA_REAR1) return FILM_SHUTTER_UNSUPPORTED;

    if (camera->exposure_mode == FILM_EXPOSURE_MANUAL) {
        if (!camera->exposure_requested || !camera->exposure.active ||
            !camera->exposure.saved_valid || camera->exposure.failed) return FILM_SHUTTER_FAILED;
        if (!camera->exposure.ready) return FILM_SHUTTER_SETTLING;
    } else if (camera->exposure_mode != FILM_EXPOSURE_NATIVE_AE || camera->exposure_requested ||
               !camera->ae_window_applied || camera->native_ae_level < FILM_EXPOSURE_MIN ||
               camera->native_ae_level > FILM_EXPOSURE_MAX) return FILM_SHUTTER_FAILED;

    const FilmRawPreparation *prepared = &camera->raw_preparation;
    if (!camera->raw_epoch || prepared->epoch != camera->raw_epoch) return FILM_SHUTTER_FAILED;
    switch (prepared->state) {
    case FILM_RAW_READY: return prepared->status == FILM_OK ? FILM_SHUTTER_READY : FILM_SHUTTER_FAILED;
    case FILM_RAW_UNPREPARED:
    case FILM_RAW_PREPARING: return FILM_SHUTTER_PREPARING;
    case FILM_RAW_RETRYABLE: return FILM_SHUTTER_RETRYABLE;
    case FILM_RAW_UNSUPPORTED: return FILM_SHUTTER_UNSUPPORTED;
    default: return FILM_SHUTTER_FAILED;
    }
}

FilmStatus film_camera_raw_shutter_check(const char *source, const FilmCamera *camera)
{
    if (!source || strcmp(source, "film-camera-shutter-raw/v1") || !film_runtime_source_valid(source))
        return FILM_STATE;
    if (!camera) return FILM_INVALID;
    switch (film_camera_raw_shutter_readiness(source, camera)) {
    case FILM_SHUTTER_READY: return FILM_OK;
    case FILM_SHUTTER_UNSUPPORTED: return FILM_UNSUPPORTED;
    default: return FILM_STATE;
    }
}
