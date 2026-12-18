#ifndef FILM_ROLL_H
#define FILM_ROLL_H
#include "ui.h"
#include "raw_darkroom.h"

enum { FILM_ROLL_COLUMNS=10, FILM_ROLL_ROWS=3, FILM_ROLL_GRID_X=10,
       FILM_ROLL_GRID_Y=87, FILM_ROLL_CELL=30, FILM_ROLL_SQUARE=24 };
typedef struct {
    unsigned first, pending_index, pending_id; /* Pending identity is for original deletion only. */
    bool deleting; /* Roll deletion modal; the active tab determines the target. */
} FilmRoll;
typedef enum {ROLL_DELETE_WAIT,ROLL_DELETE_CONFIRM,ROLL_DELETE_CANCEL} FilmRollDeleteInput;
enum {FILM_ROLL_MAX_PHOTOS=9999};
typedef struct {
    bool decode_selection[FILM_ROLL_MAX_PHOTOS+1];
    uint16_t decode_ids[FILM_ROLL_MAX_PHOTOS];
    unsigned decode_count,decode_position; /* Zero count means idle. */
} FilmRollDecode;
FilmStatus film_roll_decode_toggle(FilmRollDecode *,unsigned);
FilmStatus film_roll_decode_begin(FilmRollDecode *,const uint16_t *,unsigned,unsigned);
void film_roll_decode_advance(FilmRollDecode *,bool);
void film_roll_decode_cancel(FilmRollDecode *);
FilmRollDeleteInput film_roll_delete_input(uint32_t down,uint32_t confirm,uint32_t cancel,uint32_t actions);
FilmStatus film_roll_original_path(char *,size_t,const char *,unsigned);
typedef struct {
    unsigned id,width,height;
    FilmPixelFormat format;
    uint32_t source_crc,jpeg_crc;
} FilmRollPair;
typedef struct {
    bool written;
    FilmStatus write_status, verification_status, preview_status;
    uint64_t write_finished_tick, verify_finished_tick;
} FilmRollSaveResult;
FilmStatus film_roll_capture_save(const FilmFrame *,const char *,const char *,unsigned,FilmRollSaveResult *);
FilmStatus film_roll_capture_save_timed(const FilmFrame *, const char *, const char *,
                                        unsigned, FilmRollSaveResult *, uint64_t (*clock)(void));
FilmStatus film_roll_pair_publish(const FilmFrame *,const FilmRawScene *,const char *,unsigned);
/* Explicit preparation only. F3C is a disposable local linear scene cache,
 * not an original or a JPEG-derived darkroom input. No background repair. */
/* Optional outputs take ownership of the just-decoded scene and its recipe.
 * With NULL outputs, batch items are freed after publication. */
/* Last explicit synchronous decode's stage and errno, for IO diagnosis. */
const char *film_roll_decode_last_stage(void);
int film_roll_decode_last_errno(void);
const char *film_roll_pair_publish_last_stage(void);
FilmStatus film_roll_decode(const char *,const char *,unsigned,FilmRawScene *,FilmRecipe *);
FilmStatus film_roll_decode_load(const char *,const char *,unsigned,FilmRawScene *);
/* Resident decoded RAW scene. Its calibration key belongs to these pixels.
 * The caller initializes the cache to zero and discards it when leaving a photo. */
typedef struct {
    FilmRawScene scene;
    unsigned id, calibration;
    FilmRecipe recipe;
    char originals[512], previews[512]; /* session namespaces; never persisted */
} FilmRollScene;
void film_roll_scene_discard(FilmRollScene *);
FilmStatus film_roll_scene_decode(const char *originals,const char *previews,unsigned id,FilmRollScene *);
/* frame must be empty, with its default recipe initialized by the caller.
 * A resident hit in the same Roll never touches storage. A failed load leaves the cache empty
 * and format zero; a nonzero format denotes a successfully loaded original. */
FilmStatus film_roll_scene_load(const char *originals, const char *previews, unsigned id,
                                FilmRollScene *, FilmPixelFormat *, FilmFrame *);
FilmStatus film_roll_pair_index(const char *,unsigned,FilmRollPair *);
/* Stable source binding used by F3I and the optional F3EM RAW look record. */
uint32_t film_roll_frame_crc(const FilmFrame *);
uint32_t film_roll_source_crc(const FilmImage *);
FilmStatus film_roll_jpeg_preview(const char *,unsigned,FilmRollPair *,FilmImage *);
FilmStatus film_roll_export_preview(const char *,FilmImage *);
FilmStatus film_roll_export_thumbnail(const char *,FilmImage *);
enum { FILM_ROLL_EXPORT_NAME_BYTES = 15 };
typedef struct {
    char name[FILM_ROLL_EXPORT_NAME_BYTES];
    bool marked;
} FilmRollExport;
/* Original IDs are unique and ascending; next_number is max ID + 1.
 * An unavailable originals directory retains the historical empty-roll behavior. */
unsigned film_roll_scan_originals(const char *, uint16_t ids[FILM_ROLL_MAX_PHOTOS], unsigned *next_number);
/* Replaces the owned catalog only on success; entries start unmarked. */
FilmStatus film_roll_scan_exports(const char *, FilmRollExport **, size_t *);
size_t film_roll_marked_exports(const FilmRollExport *, size_t count);
/* Deletes marked entries, or the selected entry when none are marked.
 * Failed deletions stay in the catalog; returns the number actually removed. */
size_t film_roll_delete_exports(const char *, FilmRollExport *, size_t *, size_t *, FILE *);
bool film_roll_export_name_valid(const char *);
FilmStatus film_roll_delete_export(const char *directory, const char *name);
FilmStatus film_roll_pair_verify(const FilmFrame *,const FilmRollPair *);
FilmStatus film_roll_read_paired_frame(const char *, const FilmRollPair *, FilmFrame *);
/* A portable per-DNG seed record (same basename, .F3GS). Missing records
 * use the legacy base/CRC/id derivation. Corrupt or mismatched records fail. */
FilmStatus film_grain_seed_resolve(const char *original, uint32_t crc,
                                  unsigned roll_id, uint32_t base_seed, uint32_t *out);
FilmStatus film_grain_seed_create(const char *original, uint32_t crc, uint32_t seed);
FilmStatus film_roll_open_original(const char *, const char *, unsigned, FilmFrame *, FilmRollPair *);
FilmStatus film_roll_prepare_catalog(const char *,const char *,const uint16_t *,unsigned,
    bool (*)(unsigned,unsigned,unsigned));
size_t film_roll_grid_first(size_t first, size_t selection, size_t count);
size_t film_roll_grid_move(size_t selection, size_t count, int dx, int dy);
bool film_roll_grid_touch(size_t first, size_t count, unsigned x, unsigned y, size_t *selection);
void film_roll_sync(FilmRoll *roll, const FilmUi *ui);
void film_roll_move(FilmRoll *roll, FilmUi *ui, int dx, int dy);
bool film_roll_touch(FilmRoll *roll, FilmUi *ui, unsigned x, unsigned y);
FilmStatus film_roll_request_delete(FilmRoll *roll, const FilmUi *ui, const uint16_t *ids, unsigned count);
void film_roll_cancel_delete(FilmRoll *roll);
FilmStatus film_roll_confirm_delete(FilmRoll *roll, FilmUi *ui, uint16_t *ids, unsigned *count,
                                    const char *directory,const char *previews);
#endif
