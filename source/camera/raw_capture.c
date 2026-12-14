#include "raw_capture.h"
#include "film_runtime_contract.h"
#include <string.h>

enum { GEOMETRY_COUNT = 5, CONTROL_COUNT = 10, SEQUENCER = 0xa102, FINE = 0x3014 };
static const uint16_t addresses[CONTROL_COUNT] = {
    0x3006, 0x3008, 0x321c, 0x3330, 0x3400, 0x3012, 0x3056, 0x3058, 0x305a, 0x305c
};
static const uint16_t masks[CONTROL_COUNT] = {
    65535, 65535, 0x8f, 0x40, 0xfc00, 65535, 65535, 65535, 65535, 65535
};

bool film_raw_qa_token_valid(const char *token)
{
    return film_runtime_source_valid("film-raw-capture-automation/v1") && token &&
           strlen(token) == 32 && strspn(token, "0123456789abcdef") == 32;
}

static void trace(FilmRawCaptureIo *io, const char *phase)
{
    if (io->trace) io->trace(io->context, phase, 0, 0, 0, FILM_OK);
}

static FilmStatus check(FilmRawCaptureIo *io, bool mcu, uint16_t address, uint16_t expected, uint16_t mask)
{
    uint16_t actual = 0;
    FilmStatus status = io->read(io->context, mcu, address, &actual);
    if (status == FILM_OK && (actual & mask) != (expected & mask)) status = FILM_STATE;
    if (status != FILM_OK && io->trace)
        io->trace(io->context, mcu ? "verify_mcu" : "verify_reg", address,
                  expected & mask, actual & mask, status);
    return status;
}

static FilmStatus controls(FilmRawCaptureIo *io, const uint16_t *values, unsigned first, unsigned end)
{
    for (unsigned i = first; i < end; ++i) {
        FilmStatus status = check(io, false, addresses[i], values[i], masks[i]);
        if (status != FILM_OK) return status;
    }
    return FILM_OK;
}

static FilmStatus exposure(FilmRawCaptureIo *io, const uint16_t *values, uint16_t seq, uint16_t fine)
{
    FilmStatus status = controls(io, values, GEOMETRY_COUNT, CONTROL_COUNT);
    if (status == FILM_OK) status = check(io, true, SEQUENCER, seq, 65535);
    if (status == FILM_OK) status = check(io, false, FINE, fine, 65535);
    return status;
}

static FilmStatus hold(FilmRawCaptureIo *io, const uint16_t *values, uint16_t seq, uint16_t fine)
{
    FilmStatus status = controls(io, values, 0, GEOMETRY_COUNT);
    return status == FILM_OK ? exposure(io, values, seq, fine) : status;
}

static FilmStatus preparation_failure(FilmRawPreparation *prepared, FilmStatus status, bool profile)
{
    prepared->state = status == FILM_DEVICE ? FILM_RAW_RETRYABLE :
                      profile && status == FILM_STATE ? FILM_RAW_UNSUPPORTED : FILM_RAW_LOST;
    return prepared->status = status;
}

FilmStatus film_raw_capture_prepare(const char *source, FilmRawCaptureIo io, uint32_t epoch,
                                    FilmRawPreparation *prepared)
{
    if (!prepared) return FILM_INVALID;
    *prepared = (FilmRawPreparation){.epoch=epoch, .state=FILM_RAW_PREPARING, .status=FILM_STATE};
    if (!source || strcmp(source, "film-camera-raw-prepare/v1") || !film_runtime_source_valid(source))
        return preparation_failure(prepared, FILM_STATE, false);
    if (!io.read || !epoch) return preparation_failure(prepared, FILM_INVALID, false);
    trace(&io, "preconditions");
    const uint16_t profile_addresses[] = {0, 0x3002, 0x3004, 0x3006, 0x3008, 0x3040, 0x300a};
    const uint16_t profile_values[] = {8832, 0, 0, 487, 647, 0x25, 704};
    for (unsigned i = 0; i < sizeof profile_values / sizeof *profile_values; ++i) {
        FilmStatus status = check(&io, false, profile_addresses[i], profile_values[i], 65535);
        if (status != FILM_OK) return preparation_failure(prepared, status, true);
    }
    prepared->native_controls[0] = 487;
    prepared->native_controls[1] = 647;
    for (unsigned i = 2; i < GEOMETRY_COUNT; ++i) {
        FilmStatus status = io.read(io.context, false, addresses[i], prepared->native_controls+i);
        if (status != FILM_OK) return preparation_failure(prepared, status, false);
    }
    if (prepared->native_controls[3] & 0x40) return preparation_failure(prepared, FILM_STATE, false);
    prepared->state = FILM_RAW_READY;
    return prepared->status = FILM_OK;
}

FilmStatus film_raw_capture_status(FilmRawCaptureResult result)
{
    return result.camera_outcome == FILM_RAW_CAMERA_LOST ? result.restore_status : result.capture_status;
}

static void record_restore(FilmRawCaptureResult *result, FilmStatus status)
{
    result->restore_status = status;
    result->camera_outcome = status == FILM_OK ? FILM_RAW_CAMERA_RESTORED : FILM_RAW_CAMERA_LOST;
}

static void restore_write(FilmRawCaptureIo *io, FilmStatus *status, bool mcu, uint16_t address, uint16_t value)
{
    FilmStatus step = io->write(io->context, mcu, address, value);
    if (*status == FILM_OK) *status = step;
}

FilmStatus film_raw_capture_transaction_result(const char *source, FilmRawCaptureIo io,
    const FilmRawPreparation *prepared, uint32_t epoch, FilmRawCaptureResult *result)
{
    if (!result) return FILM_INVALID;
    *result = (FilmRawCaptureResult){.capture_status=FILM_STATE};
    if (!source || strcmp(source, "film-camera-raw-capture/v1") || !film_runtime_source_valid(source))
        return FILM_STATE;
    if (!prepared || prepared->state != FILM_RAW_READY || prepared->status != FILM_OK ||
        !epoch || prepared->epoch != epoch || prepared->native_controls[0] != 487 ||
        prepared->native_controls[1] != 647 || (prepared->native_controls[3] & 0x40)) return FILM_STATE;
    if (!io.read || !io.write || !io.lock || !io.frame || !io.idle || !io.restore_auto)
        return result->capture_status = FILM_INVALID;
    uint16_t saved[CONTROL_COUNT] = {0}, target[CONTROL_COUNT], seq = 0, fine = 0;
    memcpy(saved, prepared->native_controls, sizeof prepared->native_controls);
    FilmStatus status = io.read(io.context, true, SEQUENCER, &seq);
    if (status != FILM_OK) return result->capture_status = status;

    trace(&io, "lock_auto");
    status = io.lock(io.context);
    if (status == FILM_OK) status = io.read(io.context, false, FINE, &fine);
    /* Save the actual shutter-time exposure after disabling automation. */
    for (unsigned i = GEOMETRY_COUNT; status == FILM_OK && i < CONTROL_COUNT; ++i) {
        status = io.read(io.context, false, addresses[i], saved+i);
        if (status == FILM_OK && prepared->prepared_manual && saved[i] != prepared->prepared_exposure[i-GEOMETRY_COUNT]) {
            status = FILM_STATE;
            result->manual_drift = true;
            if (io.trace) io.trace(io.context, "verify_reg", addresses[i],
                prepared->prepared_exposure[i-GEOMETRY_COUNT], saved[i], status);
        }
    }
    if (status != FILM_OK) {
        result->capture_status = status;
        trace(&io, "restore");
        /* An incomplete snapshot authorizes no sensor register writes. The
         * automation request may already have partly applied. */
        FilmStatus restore = io.idle(io.context);
        if (restore == FILM_OK) restore = io.restore_auto(io.context);
        record_restore(result, restore);
        return film_raw_capture_status(*result);
    }

    memcpy(target, saved, sizeof target);
    target[0] = 479;
    target[1] = 639;
    target[2] = (saved[2] & ~0x8fu) | 131;
    target[3] = saved[3] | 0x40;
    target[4] = (saved[4] & 0x3ff) | (30u << 10);
    const uint16_t locked_seq = seq & ~13u;
    trace(&io, "native_gate");
    status = io.write(io.context, true, SEQUENCER, locked_seq);
    if (status == FILM_OK) status = check(&io, true, SEQUENCER, locked_seq, 65535);
    if (status == FILM_OK) status = io.frame(io.context, false, false);
    if (status == FILM_OK) status = exposure(&io, saved, locked_seq, fine);

    unsigned geometry_attempted = 0;
    if (status == FILM_OK) trace(&io, "raw_switch");
    while (status == FILM_OK && geometry_attempted < GEOMETRY_COUNT) {
        unsigned i = geometry_attempted++;
        /* A failed IPC reply does not prove the write was rejected. */
        status = io.write(io.context, false, addresses[i], target[i]);
    }
    if (status == FILM_OK) {
        trace(&io, "raw_retain");
        status = controls(&io, target, 0, GEOMETRY_COUNT);
    }
    if (status == FILM_OK) status = io.frame(io.context, true, true);
    result->raw_received = status == FILM_OK;
    if (status == FILM_OK) status = hold(&io, target, locked_seq, fine);
    result->raw_valid = status == FILM_OK;
    if (result->raw_valid) {
        result->exposure_words[0]=saved[GEOMETRY_COUNT];
        result->exposure_words[1]=fine;
        memcpy(result->exposure_words+2,saved+GEOMETRY_COUNT+1,4*sizeof(uint16_t));
        trace(&io, "raw_valid");
    }
    result->capture_status = status;

    trace(&io, "restore");
    FilmStatus restore = io.idle(io.context);
    if (restore == FILM_OK) {
        /* The sequencer operation and a gate frame can change coarse/gains
         * indirectly. Their complete snapshot is always eligible here. */
        for (unsigned i = CONTROL_COUNT; i > GEOMETRY_COUNT; --i)
            restore_write(&io, &restore, false, addresses[i-1], saved[i-1]);
        while (geometry_attempted) {
            unsigned i = --geometry_attempted;
            restore_write(&io, &restore, false, addresses[i], saved[i]);
        }
        restore_write(&io, &restore, true, SEQUENCER, seq);
        FilmStatus verified = hold(&io, saved, seq, fine);
        if (restore == FILM_OK) restore = verified;
        if (restore == FILM_OK) restore = io.restore_auto(io.context);
        if (restore == FILM_OK) restore = io.frame(io.context, false, false);
    }
    record_restore(result, restore);
    return film_raw_capture_status(*result);
}
