#ifndef FILM_STORAGE_INTERNAL_H
#define FILM_STORAGE_INTERNAL_H

#include "roll.h"

typedef struct { FILE *file; char *temporary; const char *destination; } FilmWrite;
typedef struct { const char *step; int system_error; } FilmRollWriteDetail;
FilmStatus film_write_begin(FilmWrite *write, const char *path);
FilmStatus film_write_end(FilmWrite *write, FilmStatus status);
FilmStatus film_write_end_new(FilmWrite *write, FilmStatus status);
FilmStatus film_write_begin_roll(FilmWrite *, const char *, FilmRollWriteDetail *);
FilmStatus film_write_end_roll(FilmWrite *, FilmStatus, FilmRollWriteDetail *);
FilmStatus film_jpeg_write_roll(const char *, const FilmImage *, unsigned, FilmRollWriteDetail *);
FilmStatus film_frame_read_stream(FILE *,FilmFrame *);
FilmStatus film_dng_write_new(const char *, const FilmFrame *);
FilmStatus film_dng_verify_original(const char *, const FilmFrame *);
uint32_t film_roll_source_crc(const FilmImage *);
FilmStatus film_roll_pair_publish_with_crc(const FilmFrame *,const FilmRawScene *,
    const char *,unsigned,const uint32_t *,FilmRollWriteDetail *);

#endif
