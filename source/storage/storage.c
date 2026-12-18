#include "storage_internal.h"
#include "darkroom.h"
#include <errno.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __3DS__
#include <3ds.h>
#endif

enum { PROFILE_BYTES = 172, FRAME_HEADER = 304, FRAME_HEADER_V2 = 308, VERSION = 1 };
enum { FRAME_HEADER_V3 = FRAME_HEADER_V2 + 4 * FILM_TONE_COUNT };
enum { FRAME_HEADER_V4 = FRAME_HEADER_V3 + 4 * FILM_TONE_COUNT + 4 };
enum { FRAME_HEADER_V5 = FRAME_HEADER_V4 + 4 * FILM_TONE_COUNT };
enum { FRAME_HEADER_V6 = FRAME_HEADER_V5 + 28 };
_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24,
               "Film format requires binary32");

static void put32(uint8_t *p, uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(n >> (i * 8));
}

static uint32_t get32(const uint8_t *p)
{
    uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i) n |= (uint32_t)p[i] << (i * 8);
    return n;
}

static void put_float(uint8_t *p, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    put32(p, bits);
}

static float get_float(const uint8_t *p)
{
    uint32_t bits = get32(p);
    float value;
    memcpy(&value, &bits, 4);
    return value;
}

static void put_hsl(uint8_t *p, FilmHsl hsl)
{
    put_float(p, hsl.hue);
    put_float(p + 4, hsl.saturation);
    put_float(p + 8, hsl.lightness);
}

static FilmHsl get_hsl(const uint8_t *p)
{
    return (FilmHsl){get_float(p), get_float(p + 4), get_float(p + 8)};
}

static void put_profile(uint8_t *p, const FilmProfile *profile)
{
    put32(p, profile->input);
    put32(p + 4, profile->output);
    put_float(p + 8, profile->strength);
    put_float(p + 12, profile->exposure);
    put_hsl(p + 16, profile->global);
    for (unsigned i = 0; i < 12; ++i) put_hsl(p + 28 + i * 12, profile->zones[i]);
}

static FilmProfile get_profile(const uint8_t *p)
{
    FilmProfile profile = {.input = get32(p), .output = get32(p + 4),
        .strength = get_float(p + 8), .exposure = get_float(p + 12), .global = get_hsl(p + 16)};
    for (unsigned i = 0; i < 12; ++i) profile.zones[i] = get_hsl(p + 28 + i * 12);
    return profile;
}

static uint32_t crc32(uint32_t crc, const uint8_t *data, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return crc;
}

FilmStatus film_write_begin(FilmWrite *write, const char *path)
{
    if (!path || !*path) return FILM_INVALID;
    size_t length = strlen(path);
    char *temporary = malloc(length + sizeof ".tmp.XXXXXX");
    if (!temporary) return FILM_NOMEM;
    memcpy(temporary, path, length);
    memcpy(temporary + length, ".tmp.XXXXXX", sizeof ".tmp.XXXXXX");
    int fd = mkstemp(temporary);
    if (fd < 0) { free(temporary); return FILM_IO; }
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        int error = errno;
        close(fd); remove(temporary); free(temporary);
        errno = error;
        return FILM_IO;
    }
    *write = (FilmWrite){file, temporary, path};
    return FILM_OK;
}

FilmStatus film_write_end(FilmWrite *write, FilmStatus status)
{
    if (fclose(write->file) != 0 && status == FILM_OK) status = FILM_IO;
    if (status == FILM_OK && rename(write->temporary, write->destination) != 0) status = FILM_IO;
    if (status != FILM_OK) remove(write->temporary);
    free(write->temporary);
    return status;
}

FilmStatus film_write_begin_roll(FilmWrite *write, const char *path, FilmRollWriteDetail *detail)
{
    errno = 0;
    FILE *file = fopen(path, "wb");
    if (!file) {
        if (detail) *detail = (FilmRollWriteDetail){"open", errno};
        return FILM_IO;
    }
    *write = (FilmWrite){.file = file, .destination = path};
    return FILM_OK;
}

FilmStatus film_write_end_roll(FilmWrite *write, FilmStatus status, FilmRollWriteDetail *detail)
{
    FilmRollWriteDetail failure = {"write", status == FILM_IO ? errno : 0};
    if (fclose(write->file) != 0 && status == FILM_OK) {
        status = FILM_IO;
        failure = (FilmRollWriteDetail){"close", errno};
    }
    if (status != FILM_OK) {
        if (detail) *detail = failure;
        errno = failure.system_error;
    }
    return status;
}

static FilmStatus write_end_new(FilmWrite *write, FilmStatus status, FilmPresetWriteDetail *detail)
{
    if (fclose(write->file) != 0 && status == FILM_OK) {
        status = FILM_IO;
        if (detail) *detail = (FilmPresetWriteDetail){"close", errno, 0};
    }
    if (status == FILM_OK) {
        if (detail) *detail = (FilmPresetWriteDetail){.preset_write_stage="publish"};
#ifdef __3DS__
        /* libctru POSIX rename can delete the destination before retrying.
         * Publish directly through the SD service's no-replace operation. */
        const char prefix[] = "sdmc:/";
        if (strncmp(write->destination, prefix, sizeof prefix - 1)) status = FILM_INVALID;
        else {
            FS_Archive archive;
            Result rc = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
            if (R_SUCCEEDED(rc)) {
                rc = FSUSER_RenameFile(archive, fsMakePath(PATH_ASCII, write->temporary + 5),
                                      archive, fsMakePath(PATH_ASCII, write->destination + 5));
                FSUSER_CloseArchive(archive);
            }
            if (R_FAILED(rc)) {
                if (detail) detail->preset_fs_result = (uint32_t)rc;
                status = R_DESCRIPTION(rc) == RD_ALREADY_EXISTS ? FILM_STATE : FILM_IO;
            }
        }
#else
        if (link(write->temporary, write->destination) != 0) {
            if (detail) detail->system_error = errno;
            status = errno == EEXIST ? FILM_STATE : FILM_IO;
        }
#endif
    }
#ifndef __3DS__
    remove(write->temporary); /* The destination keeps its link after publication. */
#else
    if (status != FILM_OK) remove(write->temporary);
#endif
    free(write->temporary);
    return status;
}

FilmStatus film_write_end_new(FilmWrite *write, FilmStatus status)
{
    return write_end_new(write, status, NULL);
}

FilmStatus film_profile_write(const char *path, const FilmProfile *profile)
{
    FilmStatus status = film_profile_validate(profile);
    if (status != FILM_OK) return status;
    uint8_t data[PROFILE_BYTES + 12] = {'F', '3', 'P', 'R'};
    put32(data + 4, VERSION);
    put_profile(data + 8, profile);
    put32(data + 8 + PROFILE_BYTES, ~crc32(UINT32_MAX, data, 8 + PROFILE_BYTES));
    FilmWrite write;
    status = film_write_begin(&write, path);
    if (status != FILM_OK) return status;
    status = fwrite(data, 1, sizeof data, write.file) == sizeof data ? FILM_OK : FILM_IO;
    return film_write_end(&write, status);
}

static FilmStatus end_of_record(FILE *file)
{
    if (fgetc(file) != EOF) return FILM_CORRUPT;
    return ferror(file) ? FILM_IO : FILM_OK;
}

FilmStatus film_profile_read(const char *path, FilmProfile *profile)
{
    if (!path || !profile) return FILM_INVALID;
    FILE *file = fopen(path, "rb");
    if (!file) return FILM_IO;
    uint8_t data[PROFILE_BYTES + 12];
    FilmStatus status = FILM_CORRUPT;
    if (fread(data, 1, sizeof data, file) == sizeof data && !memcmp(data, "F3PR", 4)) {
        status = end_of_record(file);
        if (status == FILM_OK && get32(data + 4) != VERSION) status = FILM_UNSUPPORTED;
        if (status == FILM_OK && get32(data + 8 + PROFILE_BYTES) !=
                                 ~crc32(UINT32_MAX, data, 8 + PROFILE_BYTES)) status = FILM_CORRUPT;
        if (status == FILM_OK) {
            FilmProfile decoded = get_profile(data + 8);
            status = film_profile_validate(&decoded);
            if (status == FILM_OK) *profile = decoded;
        }
    }
    if (ferror(file)) status = FILM_IO;
    fclose(file);
    return status;
}

static void pack_recipe(uint8_t *header, unsigned version, const FilmRecipe *r)
{
    header[48] = r->aspect;
    header[49] = r->scale;
    header[50] = r->filter;
    header[51] = r->yuv;
    put32(header + 52, r->grain_seed);
    put_float(header + 56, r->grain_amount);
    put32(header + 60, r->jpeg_quality);
    memcpy(header + 64, r->lut_id, strlen(r->lut_id) + 1);
    put_profile(header + 128, &r->profile);
    if (version >= 2) put_float(header + FRAME_HEADER - 4, r->base_saturation);
    if (version >= 3)
        for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
            put_float(header + FRAME_HEADER_V2 - 4 + 4 * i, r->tone.value[i]);
    if (version >= 4) {
        for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
            put_float(header + FRAME_HEADER_V3 - 4 + 4 * i, r->input_tone.value[i]);
        put32(header + FRAME_HEADER_V4 - 8, (uint32_t)(r->sharpness + 5));
    }
    if (version >= 5)
        for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
            put_float(header + FRAME_HEADER_V4 - 4 + 4 * i, r->output_tone.value[i]);
    if (version==6) {
        unsigned values[]={r->white_balance.kelvin,(unsigned)(r->white_balance.red+9),
            (unsigned)(r->white_balance.blue+9),r->crop_percent,r->crop_x,r->crop_y,r->crop_positioned?1u:0u};
        for (unsigned i=0;i<7;++i) put32(header+FRAME_HEADER_V5-4+4*i,values[i]);
    }
}

static FilmStatus unpack_recipe(const uint8_t *h, unsigned version, FilmRecipe *r)
{
    r->aspect = h[48]; r->scale = h[49]; r->filter = h[50]; r->yuv = h[51];
    r->grain_seed = get32(h + 52);
    r->grain_amount = get_float(h + 56);
    if (version >= 2) r->base_saturation = get_float(h + FRAME_HEADER - 4);
    if (version >= 3)
        for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
            r->tone.value[i] = get_float(h + FRAME_HEADER_V2 - 4 + 4 * i);
    if (version >= 4) {
        for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
            r->input_tone.value[i] = get_float(h + FRAME_HEADER_V3 - 4 + 4 * i);
        uint32_t sharpness = get32(h + FRAME_HEADER_V4 - 8);
        if (sharpness > 10) return FILM_CORRUPT;
        r->sharpness = (int)sharpness - 5;
    }
    if (version >= 5)
        for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
            r->output_tone.value[i] = get_float(h + FRAME_HEADER_V4 - 4 + 4 * i);
    if (version==6) {
        uint32_t red=get32(h+FRAME_HEADER_V5),blue=get32(h+FRAME_HEADER_V5+4),flags=get32(h+FRAME_HEADER_V6-8);
        if (red>18 || blue>18 || flags>1) return FILM_CORRUPT;
        r->white_balance=(FilmWhiteBalance){get32(h+FRAME_HEADER_V5-4),(int)red-9,(int)blue-9};
        r->crop_percent=get32(h+FRAME_HEADER_V5+8);
        r->crop_x=get32(h+FRAME_HEADER_V5+12); r->crop_y=get32(h+FRAME_HEADER_V5+16);
        r->crop_positioned=flags!=0;
    }
    r->jpeg_quality = get32(h + 60);
    memcpy(r->lut_id, h + 64, sizeof r->lut_id);
    r->profile = get_profile(h + 128);
    return film_recipe_validate(r);
}

enum { PRESET_OPTIONS = FRAME_HEADER_V6, PRESET_BYTES = PRESET_OPTIONS + 48 };

FilmDarkroomPreset film_darkroom_preset_default(void)
{
    return (FilmDarkroomPreset){.recipe=film_default_recipe(), .grain=FILM_GRAIN_MEDIUM,
        .grain_size=1, .grain_shadow=.8f, .grain_mid=1.1f, .grain_highlight=.7f};
}

void film_darkroom_preset_normalize(FilmDarkroomPreset *preset)
{
    preset->recipe.crop_x = preset->recipe.crop_y = 0;
    preset->recipe.crop_positioned = false;
    if (preset->recipe.crop_percent == 100) preset->recipe.crop_percent = 0;
    /* The F3DP recipe stores the seed across reloads and batch renders. */
    if (preset->shot_curve_mode == 1) {
        preset->recipe.input_tone.value[FILM_TONE_EV] = 0;
        preset->raw_shadows = preset->raw_midtones = preset->raw_highlights = 0;
        preset->raw_shoulder = preset->raw_local = 0;
    }
}

static bool preset_options_valid(const FilmDarkroomPreset *preset)
{
    return (unsigned)preset->grain < FILM_GRAIN_COUNT &&
        film_darkroom_isp_valid(preset->raw_calibration) && preset->shot_curve_mode <= 3;
}

static bool preset_value_valid(unsigned index, float value)
{
    static const float minima[] = {.25f,0,0,0,0,-2.5f,-2.5f,-2.5f,0,0};
    static const float maxima[] = {4,2,2,2,1,2.5f,2.5f,2.5f,.95f,1};
    return isfinite(value) && value >= minima[index] && value <= maxima[index];
}

FilmStatus film_darkroom_preset_validate(const FilmDarkroomPreset *preset)
{
    if(!preset||film_recipe_validate(&preset->recipe)!=FILM_OK||!preset_options_valid(preset))
        return FILM_INVALID;
    const float values[]={preset->grain_size,preset->grain_shadow,preset->grain_mid,
        preset->grain_highlight,preset->chroma_denoise,preset->raw_shadows,preset->raw_midtones,
        preset->raw_highlights,preset->raw_shoulder,preset->raw_local};
    for(unsigned i=0;i<sizeof values/sizeof *values;++i)
        if(!preset_value_valid(i,values[i]))return FILM_INVALID;
    return FILM_OK;
}

static FilmStatus preset_record(uint8_t data[PRESET_BYTES], const FilmDarkroomPreset *preset)
{
    if (film_darkroom_preset_validate(preset)!=FILM_OK) return FILM_INVALID;
    const float values[] = {preset->grain_size, preset->grain_shadow, preset->grain_mid,
        preset->grain_highlight, preset->chroma_denoise, preset->raw_shadows,
        preset->raw_midtones, preset->raw_highlights, preset->raw_shoulder, preset->raw_local};
    memset(data, 0, PRESET_BYTES);
    memcpy(data, "F3DP", 4);
    pack_recipe(data, 6, &preset->recipe);
    uint8_t *options = data + PRESET_OPTIONS;
    options[0] = preset->grain;
    options[1] = preset->halation | (preset->grain_gpu << 1) | (preset->grain_noise_budget << 2);
    options[2] = preset->raw_calibration;
    options[3] = preset->shot_curve_mode;
    for (unsigned i = 0; i < sizeof values / sizeof *values; ++i) {
        put_float(options + 4 + i * 4, values[i] == 0 ? 0 : values[i]);
    }
    return FILM_OK;
}

bool film_darkroom_preset_is_default(const FilmDarkroomPreset *preset)
{
    if (!preset) return false;
    FilmDarkroomPreset value = *preset, defaults = film_darkroom_preset_default();
    film_darkroom_preset_normalize(&value);
    value.recipe.grain_seed=defaults.recipe.grain_seed;
    if (value.shot_curve_mode == 2) value.shot_curve_mode = 0;
    uint8_t actual[PRESET_BYTES], expected[PRESET_BYTES];
    return preset_record(actual, &value) == FILM_OK && preset_record(expected, &defaults) == FILM_OK &&
           !memcmp(actual, expected, sizeof actual);
}

typedef struct {
    FilmDarkroomPreset preset;
    uint32_t generation;
    FilmStatus status;
    bool exists;
    int error;
} PresetSlot;

static FilmStatus decode_preset_record(const uint8_t data[PRESET_BYTES], PresetSlot *slot)
{
    uint32_t version = get32(data + 4), generation = get32(data + 8);
    if (memcmp(data, "F3DP", 4) || (version < 1 || version > 3) ||
        (version >= 2 && !generation) ||
        get32(data + PRESET_BYTES - 4) != ~crc32(UINT32_MAX, data, PRESET_BYTES - 4)) return FILM_CORRUPT;
    FilmDarkroomPreset preset = {0};
    if (unpack_recipe(data, 6, &preset.recipe) != FILM_OK) return FILM_CORRUPT;
    const uint8_t *options = data + PRESET_OPTIONS;
    preset.grain = options[0];
    if (options[1] > (version >= 3 ? 7 : 3)) return FILM_CORRUPT;
    preset.halation = options[1] & 1;
    preset.grain_gpu = options[1] & 2;
    preset.grain_noise_budget = options[1] & 4;
    /* Only verified legacy records may carry retired manual profiles. */
    preset.raw_calibration = (options[2]==1 || options[2]==2) ? 0 : options[2];
    preset.shot_curve_mode = options[3];
    float *values[] = {&preset.grain_size, &preset.grain_shadow, &preset.grain_mid,
        &preset.grain_highlight, &preset.chroma_denoise, &preset.raw_shadows,
        &preset.raw_midtones, &preset.raw_highlights, &preset.raw_shoulder, &preset.raw_local};
    for(unsigned i=0;i<sizeof values/sizeof *values;++i)*values[i]=get_float(options+4+4*i);
    if(film_darkroom_preset_validate(&preset)!=FILM_OK)return FILM_CORRUPT;
    film_darkroom_preset_normalize(&preset);
    slot->generation = version >= 2 ? generation : 0;
    slot->preset = preset;
    return FILM_OK;
}

static FilmStatus read_preset_bytes(const char *path, uint8_t data[PRESET_BYTES], bool *exists, int *error)
{
    *exists = false;
    *error = 0;
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (errno == ENOENT) return FILM_OK;
        *error = errno;
        return FILM_IO;
    }
    *exists = true;
    errno = 0;
    bool complete = fread(data, 1, PRESET_BYTES, file) == PRESET_BYTES && fgetc(file) == EOF;
    if (ferror(file)) *error = errno ? errno : EIO;
    if (fclose(file) && !*error) *error = errno ? errno : EIO;
    if (*error) return FILM_IO;
    return complete ? FILM_OK : FILM_CORRUPT;
}

static void scan_preset_slot(const char *path, PresetSlot *slot)
{
    uint8_t data[PRESET_BYTES];
    slot->status = read_preset_bytes(path, data, &slot->exists, &slot->error);
    if (slot->status == FILM_OK && slot->exists) slot->status = decode_preset_record(data, slot);
}

static int newest_preset_slot(const PresetSlot slots[2])
{
    int newest = -1;
    for (int i = 0; i < 2; ++i)
        if (slots[i].exists && slots[i].status == FILM_OK &&
            (newest < 0 || slots[i].generation > slots[newest].generation)) newest = i;
    return newest;
}

static FilmStatus preset_slot_paths(const char *path, char alternate[512])
{
    if (!path || !*path) return FILM_INVALID;
    int count = snprintf(alternate, 512, "%s.bak", path);
    return count > 0 && count < 512 ? FILM_OK : FILM_INVALID;
}

FilmStatus film_darkroom_preset_write(const char *path, const FilmDarkroomPreset *preset,
                                      FilmPresetWriteDetail *details)
{
    FilmPresetWriteDetail local;
    FilmPresetWriteDetail *detail = details ? details : &local;
    *detail = (FilmPresetWriteDetail){.preset_write_stage="parameters"};
    if(film_darkroom_preset_validate(preset)!=FILM_OK)return FILM_INVALID;
    char alternate[512];
    if (preset_slot_paths(path, alternate) != FILM_OK) return FILM_INVALID;
    FilmDarkroomPreset portable = *preset;
    film_darkroom_preset_normalize(&portable);
    uint8_t data[PRESET_BYTES];
    FilmStatus status = preset_record(data, &portable);
    if (status != FILM_OK) return status;

    const char *paths[] = {path, alternate};
    PresetSlot slots[2] = {0};
    for (unsigned i = 0; i < 2; ++i) {
        scan_preset_slot(paths[i], &slots[i]);
        if (slots[i].status == FILM_IO) {
            *detail = (FilmPresetWriteDetail){"inspect", slots[i].error, 0};
            return FILM_IO;
        }
    }
    int newest = newest_preset_slot(slots);
    unsigned inactive = newest == 0 ? 1 : 0;
    uint32_t generation = newest < 0 ? 0 : slots[newest].generation;
    if (generation == UINT32_MAX) return FILM_STATE;
    put32(data + 4, portable.grain_noise_budget ? 3 : 2);
    put32(data + 8, generation + 1);
    put32(data + PRESET_BYTES - 4, ~crc32(UINT32_MAX, data, PRESET_BYTES - 4));

    /* Only retire the inactive record. The last verified copy still exists
       even if allocation, writing, publication or readback is interrupted. */
    if (slots[inactive].exists && unlink(paths[inactive]) != 0) {
        *detail = (FilmPresetWriteDetail){"retire old", errno, 0};
        return FILM_IO;
    }
    FilmWrite write;
    status = film_write_begin(&write, paths[inactive]);
    if (status != FILM_OK) {
        *detail = (FilmPresetWriteDetail){"create", status == FILM_IO ? errno : 0, 0};
        return status;
    }
    if (fwrite(data, 1, sizeof data, write.file) != sizeof data) {
        *detail = (FilmPresetWriteDetail){"write", errno, 0};
        status = FILM_IO;
    }
    status = write_end_new(&write, status, detail);
    if (status != FILM_OK) return status;

    uint8_t readback[PRESET_BYTES];
    bool exists;
    int error;
    status = read_preset_bytes(paths[inactive], readback, &exists, &error);
    if (status == FILM_OK && (!exists || memcmp(data, readback, sizeof data))) status = FILM_CORRUPT;
    if (status != FILM_OK) {
        *detail = (FilmPresetWriteDetail){"verify", error, 0};
        unlink(paths[inactive]);
    }
    return status;
}

static FilmStatus read_preset(const char *path, FilmDarkroomPreset *out,bool required)
{
    char alternate[512];
    if (!out || preset_slot_paths(path, alternate) != FILM_OK) return FILM_INVALID;
    PresetSlot slots[2] = {0};
    scan_preset_slot(path, &slots[0]);
    scan_preset_slot(alternate, &slots[1]);
    int newest = newest_preset_slot(slots);
    if (newest >= 0) {
        *out = slots[newest].preset;
        return FILM_OK;
    }
    if (slots[0].status == FILM_IO || slots[1].status == FILM_IO) return FILM_IO;
    if (slots[0].exists || slots[1].exists) return FILM_CORRUPT;
    if(required)return FILM_IO;
    *out = film_darkroom_preset_default();
    return FILM_OK;
}

FilmStatus film_darkroom_preset_read(const char *path,FilmDarkroomPreset *out)
{ return read_preset(path,out,false); }

FilmStatus film_darkroom_preset_read_required(const char *path,FilmDarkroomPreset *out)
{ return read_preset(path,out,true); }

FilmStatus film_frame_write(const char *path, const FilmFrame *frame)
{
    if (!frame || !frame->source.pixels) return FILM_INVALID;
    if(frame->source.format==FILM_RAW10_RGGB)return film_dng_write(path,frame);
    FilmStatus status = film_recipe_validate(&frame->recipe);
    if (status != FILM_OK) return status;
    const FilmImage *image = &frame->source;
    const FilmRecipe *r = &frame->recipe;
    size_t bytes = film_image_bytes(image->width, image->height, image->format);
    unsigned w, h;
    FilmRect rect;
    if (!bytes || film_scaled_dims(image->width, image->height, r->scale, &w, &h) != FILM_OK ||
        film_crop_rect(w, h, r->aspect, &rect) != FILM_OK ||
        film_composition_rect(image->width,image->height,r,&rect)!=FILM_OK) return FILM_INVALID;
    unsigned version = r->base_saturation != 0 ? 2 : VERSION;
    for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
        if (r->tone.value[i] != 0) version = 3;
    if (r->sharpness) version = 4;
    for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
        if (r->input_tone.value[i] != 0) version = 4;
    for (unsigned i = 0; i < FILM_TONE_COUNT; ++i)
        if (r->output_tone.value[i] != 0) version = 5;
    if (r->white_balance.kelvin || r->white_balance.red || r->white_balance.blue ||
        r->crop_percent || r->crop_positioned) version=6;
    size_t header_size = version == 6 ? FRAME_HEADER_V6 : version == 5 ? FRAME_HEADER_V5 : version == 4 ? FRAME_HEADER_V4 : version == 3 ? FRAME_HEADER_V3 :
                         version == 2 ? FRAME_HEADER_V2 : FRAME_HEADER;
    uint8_t header[FRAME_HEADER_V6] = {'F', '3', 'S', 'R'};
    put32(header + 4, version);
    put32(header + 8, header_size);
    put32(header + 12, (uint32_t)bytes);
    put32(header + 16, image->width);
    put32(header + 20, image->height);
    put32(header + 24, image->format);
    put32(header + 28, (uint32_t)frame->captured_at);
    put32(header + 32, (uint32_t)(frame->captured_at >> 32));
    put32(header + 36, frame->exposure_us);
    put32(header + 40, frame->iso);
    put32(header + 44, frame->camera);
    pack_recipe(header, version, r);
    uint32_t crc = crc32(UINT32_MAX, header, header_size - 4);
    put32(header + header_size - 4, ~crc32(crc, image->pixels, bytes));
    FilmWrite write;
    status = film_write_begin(&write, path);
    if (status != FILM_OK) return status;
    if (fwrite(header, 1, header_size, write.file) != header_size ||
        fwrite(image->pixels, 1, bytes, write.file) != bytes) status = FILM_IO;
    return film_write_end(&write, status);
}

static FilmStatus read_frame(FILE *file, FilmFrame *frame)
{
    uint8_t h[FRAME_HEADER_V6];
    if (fread(h, 1, 8, file) != 8 || memcmp(h, "F3SR", 4)) return FILM_CORRUPT;
    uint32_t version = get32(h + 4);
    if (version < VERSION || version > 6) return FILM_UNSUPPORTED;
    size_t header_size = version == 6 ? FRAME_HEADER_V6 : version == 5 ? FRAME_HEADER_V5 : version == 4 ? FRAME_HEADER_V4 : version == 3 ? FRAME_HEADER_V3 :
                         version == 2 ? FRAME_HEADER_V2 : FRAME_HEADER;
    if (fread(h + 8, 1, header_size - 8, file) != header_size - 8 ||
        get32(h + 8) != header_size) return FILM_CORRUPT;
    unsigned w = get32(h + 16), height = get32(h + 20);
    FilmPixelFormat format = get32(h + 24);
    size_t bytes = film_image_bytes(w, height, format);
    if (!bytes || bytes != get32(h + 12)) return FILM_CORRUPT;

    FilmStatus status = film_image_alloc(&frame->source, w, height, format);
    if (status != FILM_OK) return status;
    if (fread(frame->source.pixels, 1, bytes, file) != bytes) return FILM_CORRUPT;
    status = end_of_record(file);
    if (status != FILM_OK) return status;
    uint32_t crc = crc32(UINT32_MAX, h, header_size - 4);
    if (get32(h + header_size - 4) != ~crc32(crc, frame->source.pixels, bytes)) return FILM_CORRUPT;
    if(format==FILM_RAW10_RGGB)for(size_t i=1;i<bytes;i+=2)if(frame->source.pixels[i]>3)return FILM_CORRUPT;

    frame->captured_at = get32(h + 28) | (uint64_t)get32(h + 32) << 32;
    frame->exposure_us = get32(h + 36);
    frame->iso = get32(h + 40);
    frame->camera = get32(h + 44);
    FilmRecipe *r = &frame->recipe;
    status = unpack_recipe(h, version, r);
    if (status != FILM_OK) return status;
    unsigned scaled_w, scaled_h;
    FilmRect rect;
    if (film_scaled_dims(w, height, r->scale, &scaled_w, &scaled_h) != FILM_OK ||
        film_crop_rect(scaled_w, scaled_h, r->aspect, &rect) != FILM_OK ||
        film_composition_rect(w,height,r,&rect)!=FILM_OK) return FILM_CORRUPT;
    return FILM_OK;
}

FilmStatus film_frame_read_stream(FILE *file, FilmFrame *out)
{
    if (!file || !out) return FILM_INVALID;
    FilmFrame frame = {0};
    uint8_t magic[4];
    if (fseek(file,0,SEEK_SET)) return FILM_IO;
    size_t n=fread(magic,1,sizeof magic,file);
    if (ferror(file) || fseek(file,0,SEEK_SET)) return FILM_IO;
    FilmStatus status = n==4&&!memcmp(magic,"II\052\0",4)?film_dng_read(file,&frame):read_frame(file,&frame);
    if (ferror(file)) status = FILM_IO;
    if (status == FILM_OK) *out = frame;
    else film_frame_free(&frame);
    return status;
}

FilmStatus film_frame_read(const char *path, FilmFrame *out)
{
    if (!path || !out) return FILM_INVALID;
    FILE *file = fopen(path, "rb");
    if (!file) return FILM_IO;
    FilmStatus status = film_frame_read_stream(file,out);
    fclose(file);
    return status;
}
