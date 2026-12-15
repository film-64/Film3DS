#ifndef FILM_PLATFORM_QA_H
#define FILM_PLATFORM_QA_H
#include "platform_camera.h"
#include <stdbool.h>
#include <stdio.h>

typedef struct {
    FILE *output;
    void *soc_buffer;
    int socket_fd;
} FilmHardwareQA;

bool film_hardware_qa_open(FilmHardwareQA *qa);
bool film_hardware_qa_confirm(FilmHardwareQA *qa);
void film_hardware_qa_close(FilmHardwareQA *qa);
bool film_raw_capture_qa(const char *token,const char *recover,bool recover_only);
void film_hardware_qa_camera(FILE *output, bool send_frames);
void film_hardware_log_shutter_configuration(FILE *log);
void film_hardware_qa_run(const char *token, bool frames, FilmCamera *, char rows[6][72],
                          FILE *log, const char *const sensors[4], void (*show)(const FilmImage *, FilmYuv));
bool film_app_evidence_serve(const char *run,const char *const paths[4]);

/* Synchronous diagnostic probes initialize their output rows; the UI owns the buffer and preview callback.
 * Images passed to show are valid only for the duration of the callback. */
uint64_t film_3ds_debug_microseconds(void *context);
void film_3ds_y2r_check(FILE *log);
void film_3ds_camera_probe(char rows[6][72], FILE *log, const char *const sensors[4],
                           void (*show)(const FilmImage *, FilmYuv));
void film_3ds_native_camera_probe(FilmSensor sensor, char rows[6][72], FILE *log,
                                  const char *const sensors[4], void (*show)(const FilmImage *, FilmYuv));
void film_3ds_acceleration_probe(char rows[6][72], FILE *log);
void film_3ds_develop_quality_probe(char rows[6][72], FILE *log);
void film_3ds_layer_quality_probe(char rows[6][72], FILE *log);

#endif
