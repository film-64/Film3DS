#ifndef FILM_RAW_CAPTURE_H
#define FILM_RAW_CAPTURE_H
#include "film.h"
typedef struct {
    void *context;
    FilmStatus (*read)(void *,bool,uint16_t,uint16_t *);
    FilmStatus (*write)(void *,bool,uint16_t,uint16_t);
    FilmStatus (*lock)(void *);
    FilmStatus (*frame)(void *,bool,bool);
    FilmStatus (*idle)(void *);
    FilmStatus (*restore_auto)(void *);
    void (*trace)(void *,const char *,uint16_t,uint16_t,uint16_t,FilmStatus);
} FilmRawCaptureIo;
typedef enum {
    FILM_RAW_UNPREPARED, FILM_RAW_PREPARING, FILM_RAW_READY, FILM_RAW_RETRYABLE,
    FILM_RAW_UNSUPPORTED, FILM_RAW_LOST
} FilmRawPreparationState;
typedef struct {
    FilmRawPreparationState state;
    uint32_t epoch;
    uint16_t native_controls[5];
    bool prepared_manual;
    uint16_t prepared_exposure[5];
    FilmStatus status;
} FilmRawPreparation;
FilmStatus film_raw_capture_prepare(const char *,FilmRawCaptureIo,uint32_t,FilmRawPreparation *);
typedef enum { FILM_RAW_CAMERA_UNCHANGED, FILM_RAW_CAMERA_RESTORED,
               FILM_RAW_CAMERA_LOST } FilmRawCameraOutcome;
/* The result records acquisition and recovery separately. Only raw_valid
 * gives the caller ownership of a publishable frame. */
typedef struct {
    bool raw_received, raw_valid, dma_quarantined, manual_drift;
    uint16_t exposure_words[6];
    FilmRawCameraOutcome camera_outcome;
    FilmStatus capture_status, restore_status;
    uint64_t raw_arm_tick, raw_valid_tick, camera_done_tick;
} FilmRawCaptureResult;
FilmStatus film_raw_capture_status(FilmRawCaptureResult);
FilmStatus film_raw_capture_transaction_result(const char *,FilmRawCaptureIo,const FilmRawPreparation *,uint32_t,FilmRawCaptureResult *);
bool film_raw_qa_token_valid(const char *);
#endif
