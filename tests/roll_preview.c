#include "roll.h"
#include "darkroom.h"
#include "layered_grain.h"
#include "film_runtime_contract.h"
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <time.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static unsigned notified;
static bool note(unsigned i,unsigned total,unsigned id){assert(i&&total&&id);++notified;return true;}
static bool cancel(unsigned i,unsigned total,unsigned id){(void)i;(void)total;(void)id;return false;}

static void write_legacy_cache_header(FILE *file, uint8_t version)
{
    uint8_t header[64];
    assert(fread(header, 1, sizeof header, file) == sizeof header);
    header[4] = version;
    header[5] = header[6] = header[7] = 0;
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < 60; ++i) {
        crc ^= header[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    for (unsigned i = 0; i < 4; ++i) header[60+i] = (uint8_t)(~crc >> (8*i));
    assert(fseek(file, 0, SEEK_SET) == 0);
    assert(fwrite(header, 1, sizeof header, file) == sizeof header);
}

static void raw_cluster_decode(void)
{
    char directory[] = "build/roll-defects.XXXXXX";
    assert(mkdtemp(directory));
    char original[128], jpeg[128], index[128], cache[128];
    assert(film_roll_original_path(original,sizeof original,directory,1)==FILM_OK);
    snprintf(jpeg,sizeof jpeg,"%s/ROLL0001.JPG",directory);
    snprintf(index,sizeof index,"%s/ROLL0001.F3I",directory);
    snprintf(cache,sizeof cache,"%s/ROLL0001.F3C",directory);

    FilmFrame frame = {.recipe = film_default_recipe()};
    assert(film_image_alloc(&frame.source,16,12,FILM_RAW10_RGGB)==FILM_OK);
    for (unsigned i = 0; i < 16*12; ++i) {
        frame.source.pixels[2*i] = 13;
        frame.source.pixels[2*i+1] = 2;
    }
    frame.source.pixels[2*(3*16+3)] = frame.source.pixels[2*(3*16+5)] = 225;
    const unsigned dropouts[] = {7, 6*16+8, 8*16+8, 8*16+11};
    for (unsigned i = 0; i < sizeof dropouts / sizeof *dropouts; ++i) {
        frame.source.pixels[2*dropouts[i]] = 0;
        frame.source.pixels[2*dropouts[i]+1] = 0;
    }
    FilmRollSaveResult save;
    assert(film_roll_capture_save(&frame,original,directory,1,&save)==FILM_OK);
    assert(film_roll_decode(directory,directory,1,NULL,NULL)==FILM_OK);
    FilmRawScene scene = {0};
    for (uint8_t version = 2; version < FILM_RAW_SCENE_CACHE_VERSION; ++version) {
        FILE *file = fopen(cache,"r+b");
        assert(file);
        write_legacy_cache_header(file,version);
        assert(fclose(file)==0);
        assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_CORRUPT);
        assert(!scene.pixels);
    }
    const char *outputs[] = {cache, jpeg, index};
    struct stat existing[3];
    for (unsigned i = 0; i < 3; ++i) assert(stat(outputs[i], &existing[i]) == 0);
    assert(film_roll_decode(directory,directory,1,NULL,NULL)==FILM_OK);
    for (unsigned i = 0; i < 3; ++i) {
        struct stat rewritten;
        assert(stat(outputs[i], &rewritten) == 0 && rewritten.st_ino == existing[i].st_ino);
    }
    assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_OK);
    float neutral = 54.f / 1023.f;
    for (unsigned i = 0; i < 16*12; ++i) {
        FilmRgb p = scene.pixels[i];
        assert(fabsf(p.r-neutral)<1e-7f && fabsf(p.g-neutral)<1e-7f && fabsf(p.b-neutral)<1e-7f);
    }
    FilmFrame saved = {0};
    assert(film_frame_read(original,&saved)==FILM_OK);
    assert(saved.source.format==FILM_RAW10_RGGB && saved.source.width==16 && saved.source.height==12);
    assert(!memcmp(frame.source.pixels,saved.source.pixels,16*12*2));
    film_frame_free(&saved);
    film_raw_scene_free(&scene);
    film_frame_free(&frame);
    assert(unlink(original)==0 && unlink(jpeg)==0 && unlink(index)==0 && unlink(cache)==0 && rmdir(directory)==0);
    puts("PASS DNG cluster and zero dropout repair, legacy cache rejection, same-file overwrite and exact original");
}

static void preview(void)
{
    char directory[]="build/roll-pair.XXXXXX";int fd=mkstemp(directory);assert(fd>=0);close(fd);unlink(directory);assert(mkdir(directory,0700)==0);
    FilmFrame raw={.recipe=film_default_recipe(),.shot_wb={133,128,105}},native={.recipe=film_default_recipe()};
    assert(film_image_alloc(&raw.source,16,12,FILM_RAW10_RGGB)==FILM_OK);
    for(unsigned i=0;i<192;++i){raw.source.pixels[2*i]=50+i%30;raw.source.pixels[2*i+1]=i%4;}
    uint8_t before[384];memcpy(before,raw.source.pixels,sizeof before);
    assert(film_image_alloc(&native.source,16,12,FILM_YUYV)==FILM_OK);memset(native.source.pixels,128,384);
    FilmImage image={0};FilmRollPair pair={0};FilmRollSaveResult save;
    char original[512],jpeg[512],index[512];
    assert(film_roll_original_path(original,sizeof original,directory,1)==FILM_OK);
    snprintf(jpeg,sizeof jpeg,"%s/ROLL0001.JPG",directory);snprintf(index,sizeof index,"%s/ROLL0001.F3I",directory);
    assert(access(original,F_OK)!=0);
    assert(film_roll_capture_save(&raw,original,directory,1,&save)==FILM_OK);
    assert(save.written&&save.verification_status==FILM_OK&&save.preview_status==FILM_STATE);
    assert(access(original,F_OK)==0&&access(index,F_OK)!=0&&access(jpeg,F_OK)!=0);
    assert(film_roll_jpeg_preview(directory,1,&pair,&image)==FILM_IO);
    assert(access(index,F_OK)!=0);
    FilmRawScene scene={0},direct={0},resident={0};FilmRecipe decoded_recipe;
    assert(film_roll_decode(directory,directory,1,&resident,&decoded_recipe)==FILM_OK);
    assert(resident.pixels&&resident.width==16&&resident.height==12);
    assert(film_recipe_validate(&decoded_recipe)==FILM_OK);
    assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_OK);
    assert(film_raw_frame_scene(&raw,NULL,&direct)==FILM_OK);
    assert(scene.width==16&&scene.height==12&&!memcmp(scene.pixels,direct.pixels,192*sizeof(FilmRgb)));
    assert(!memcmp(resident.pixels,direct.pixels,192*sizeof(FilmRgb)));
    assert(film_roll_decode(directory,directory,1,&resident,&decoded_recipe)==FILM_INVALID);
    film_raw_scene_free(&resident);
    FilmRollScene resident_cache={0};
    assert(film_roll_scene_decode(directory,directory,1,&resident_cache)==FILM_OK);
    FilmRgb *resident_pixels=resident_cache.scene.pixels;
    resident_cache.recipe.input_tone.value[FILM_TONE_EV]=.5f;
    FilmFrame source={.recipe=film_default_recipe()};
    FilmPixelFormat format=0;
    assert(film_roll_scene_load(directory,directory,1,&resident_cache,&format,&source)==FILM_OK);
    assert(format==FILM_RAW10_RGGB && source.source.width==16 && source.source.height==12);
    assert(!source.source.pixels && resident_cache.scene.pixels==resident_pixels);
    assert(source.recipe.input_tone.value[FILM_TONE_EV]==.5f);
    assert(!memcmp(resident_cache.scene.pixels,direct.pixels,192*sizeof(FilmRgb)));
    film_frame_free(&source);
    source=(FilmFrame){.recipe=film_default_recipe()};
    /* Same number in another Roll must miss even while the previous decode is resident. */
    assert(film_roll_scene_load("/nonexistent","/nonexistent",1,&resident_cache,&format,&source)==FILM_IO);
    assert(!resident_cache.scene.pixels && !resident_cache.id && !resident_cache.calibration && !format);
    assert(!source.source.pixels && !source.source.width && !source.source.height);
    film_frame_free(&source);
    source=(FilmFrame){.recipe=film_default_recipe()};
    assert(film_roll_scene_load(directory,directory,1,&resident_cache,&format,&source)==FILM_OK);
    assert(format==FILM_RAW10_RGGB && resident_cache.id==1 && !source.source.pixels);
    assert(!memcmp(resident_cache.scene.pixels,direct.pixels,192*sizeof(FilmRgb)));
    film_frame_free(&source);
    char legacy[512];
    snprintf(legacy,sizeof legacy,"%s/ROLL0002.F3S",directory);
    assert(film_frame_write(legacy,&native)==FILM_OK);
    assert(film_roll_decode(directory,directory,2,NULL,NULL)==FILM_OK);
    source=(FilmFrame){.recipe=film_default_recipe()};
    assert(film_roll_scene_load(directory,directory,2,&resident_cache,&format,&source)==FILM_OK);
    assert(format==FILM_YUYV && !resident_cache.id && !resident_cache.scene.pixels);
    assert(source.source.width==16 && source.source.height==12 &&
           !memcmp(source.source.pixels,native.source.pixels,384));
    film_frame_free(&source);
    assert(unlink(legacy)==0);
    snprintf(legacy,sizeof legacy,"%s/ROLL0002.JPG",directory);assert(unlink(legacy)==0);
    snprintf(legacy,sizeof legacy,"%s/ROLL0002.F3I",directory);assert(unlink(legacy)==0);
    FilmDarkroomPreset preset=film_darkroom_preset_default();
    preset.recipe.grain_amount=0;
    preset.shot_curve_mode=0;
    FilmDarkroom preparation={0};
    FilmFrame prepared={0};
    FilmDevelopOptions prepared_options={0};
    FilmRawScene empty={0};
    unsigned key=0;
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        NULL,&key,&preset,NULL,&prepared,&prepared_options)==FILM_STATE);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &empty,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(empty.pixels && key==0 && !memcmp(empty.pixels,direct.pixels,192*sizeof(FilmRgb)));
    film_raw_scene_free(&empty);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,NULL,&preset,NULL,&prepared,&prepared_options)==FILM_STATE);
    FilmRgb *pixels=scene.pixels;
    preset.raw_calibration=1; /* retired ISP ID */
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_INVALID);
    assert(scene.pixels==pixels && key==0);
    preset.raw_calibration=0;
    preset.chroma_denoise=0;
    assert(film_darkroom_prepare_original("/nonexistent","/nonexistent",&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(scene.pixels==pixels && !prepared.source.pixels && prepared_options.chroma_denoise==0);
    key=FILM_CCM_TRIAL;
    assert(film_darkroom_prepare_original("/nonexistent","/nonexistent",&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)!=FILM_OK);
    assert(scene.pixels==pixels && key==FILM_CCM_TRIAL);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(key==0 && !memcmp(scene.pixels,direct.pixels,192*sizeof(FilmRgb)));

    /* A WB-only capture keeps the prior scene on strict rejection. Explicit
     * WB-only mode uses a different cache key and never inserts a guess CCM. */
    pixels=scene.pixels;
    preset.raw_calibration=FILM_REGISTER_WB;
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_STATE);
    assert(scene.pixels==pixels && key==0 && !strcmp(preparation.failure_phase,"Shot CCM unavailable"));
    preset.raw_calibration=FILM_SHOT_WB_ONLY;
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(key==FILM_SHOT_WB_ONLY && memcmp(scene.pixels,direct.pixels,192*sizeof(FilmRgb)));
    FilmRawIsp wb=film_raw_isp_default();
    wb.wb[0]=133.f/128;wb.wb[2]=105.f/128;
    FilmDevelopOptions wb_input={.raw_isp=&wb};
    assert(film_raw_frame_scene(&raw,&wb_input,&empty)==FILM_OK);
    assert(!memcmp(scene.pixels,empty.pixels,192*sizeof(FilmRgb)));
    film_raw_scene_free(&empty);
    preset.raw_calibration=0;
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(key==0 && !memcmp(scene.pixels,direct.pixels,192*sizeof(FilmRgb)));

    /* The same cached or reopened original resolves the persisted absolute
     * seed, independent of the selected preset. Old rolls keep derivation. */
    preset.recipe.grain_amount=.5f;
    preset.grain_noise_budget=true;
    uint32_t source_crc=film_roll_frame_crc(&raw);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(prepared.recipe.grain_seed==film_grain_seed(preset.recipe.grain_seed,source_crc,1));
    assert(prepared_options.grain_noise_budget);
    assert(film_grain_seed_create(original,source_crc,42)==FILM_OK);
    assert(film_grain_seed_create(original,source_crc,43)==FILM_STATE);
    for(unsigned i=0;i<2;++i){
        if(i){ film_raw_scene_free(&scene);key=0; }
        preset.recipe.grain_seed+=1;
        assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
            &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
        assert(prepared.recipe.grain_seed==42 && prepared_options.grain_noise_budget);
    }
    char seed_file[512];snprintf(seed_file,sizeof seed_file,"%s/ROLL0001.F3GS",directory);
    assert(unlink(seed_file)==0);
    assert(film_grain_seed_create(original,source_crc^1,42)==FILM_OK);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_CORRUPT);
    assert(!strcmp(preparation.failure_phase,"Grain seed record"));
    assert(unlink(seed_file)==0);
    preset.recipe.grain_amount=0;
    preset.grain_noise_budget=false;

    /* Both batch and interactive paths resolve Shot from the verified pair.
     * A resident fitted reference survives later edits without disk access. */
    preset.shot_curve_mode=1;
    FilmExposureMatrix reference=film_exposure_matrix_default();
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,&reference,&prepared,&prepared_options)==FILM_IO);
    assert(!reference.fitted && !strcmp(preparation.failure_phase,"Shot reference"));
    FilmRollPair binding={0};
    assert(film_roll_pair_index(directory,1,&binding)==FILM_OK);
    FilmExposureMatrix shot=film_exposure_matrix_default();
    shot.id=1;shot.source_crc=binding.source_crc;
    shot.preview_valid=shot.fitted=true;
    shot.preview_linear[0]=.05f;shot.preview_linear[1]=.3f;shot.preview_linear[2]=.8f;
    shot.shot=(FilmExposureCurve){.ev=.5f,.shadows=.25f,.shoulder=.2f};
    assert(film_exposure_matrix_write(directory,&shot)==FILM_OK);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,NULL,&prepared,&prepared_options)==FILM_OK);
    assert(prepared.recipe.input_tone.value[FILM_TONE_EV]==.5f && prepared_options.raw_shadows==.25f);
    assert(film_darkroom_prepare_original(directory,directory,&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,&reference,&prepared,&prepared_options)==FILM_OK);
    assert(reference.fitted && reference.source_crc==binding.source_crc &&
           prepared.recipe.input_tone.value[FILM_TONE_EV]==.5f && prepared_options.raw_shoulder==.2f);
    char reference_path[512];
    snprintf(reference_path,sizeof reference_path,"%s/ROLL0001.F3E",directory);
    assert(unlink(reference_path)==0);
    assert(film_darkroom_prepare_original("/nonexistent","/nonexistent",&preparation,1,FILM_RAW10_RGGB,
        &scene,&key,&preset,&reference,&prepared,&prepared_options)==FILM_OK);
    assert(prepared.recipe.input_tone.value[FILM_TONE_EV]==.5f && prepared_options.raw_shadows==.25f);
    film_frame_free(&prepared);
    FilmDarkroom cached={0},fresh={0};
    raw.recipe.white_balance=(FilmWhiteBalance){4500,2,-1};raw.recipe.input_tone.value[FILM_TONE_EV]=.5f;
    FilmDevelopOptions options={.raw_shadows=.5f,.raw_shoulder=.75f};
    assert(film_darkroom_scene_preview(&cached,&scene,&raw.recipe,NULL,&options)==FILM_OK);
    assert(film_darkroom_preview(&fresh,&raw,NULL,&options)==FILM_OK);
    assert(cached.preview.width==fresh.preview.width&&cached.preview.height==fresh.preview.height);
    assert(!memcmp(cached.preview.pixels,fresh.preview.pixels,film_image_bytes(fresh.preview.width,fresh.preview.height,FILM_RGB24)));
    assert(!memcmp(cached.composition_view.pixels,fresh.composition_view.pixels,576));
    assert(fresh.preview.pixels&&fresh.composition_view.pixels);
    assert(film_darkroom_render_output(&fresh,&raw,&scene,NULL,&options)==FILM_OK);
    assert(!fresh.canvas.pixels&&!fresh.composition_view.pixels);
    assert(cached.preview.width==fresh.preview.width&&cached.preview.height==fresh.preview.height);
    assert(!memcmp(cached.preview.pixels,fresh.preview.pixels,film_image_bytes(fresh.preview.width,fresh.preview.height,FILM_RGB24)));
    FilmRawIsp calibration=film_raw_isp_default();options.raw_isp=&calibration;
    assert(film_darkroom_scene_preview(&cached,&scene,&raw.recipe,NULL,&options)==FILM_STATE);
    assert(!cached.preview.pixels && !cached.composition_view.pixels && !cached.canvas.pixels);
    assert(film_darkroom_render_output(&fresh,&raw,&scene,NULL,&options)==FILM_STATE);
    assert(!fresh.preview.pixels && !fresh.composition_view.pixels && !fresh.canvas.pixels);
    assert(film_darkroom_finish(&fresh,true,NULL)==FILM_STATE);
    film_darkroom_discard(&cached);film_darkroom_discard(&fresh);
    film_raw_scene_free(&scene);film_raw_scene_free(&direct);raw.recipe=film_default_recipe();
    FilmImage plain={0},edited={0};
    assert(film_roll_jpeg_preview(directory,1,NULL,&plain)==FILM_OK);
    raw.recipe.grain_amount=1;raw.recipe.sharpness=5;raw.recipe.white_balance=(FilmWhiteBalance){1000,9,-9};
    raw.recipe.input_tone.value[FILM_TONE_EV]=2;strcpy(raw.recipe.lut_id,"must-not-load.cube");
    assert(film_roll_pair_publish(&raw,NULL,directory,1)==FILM_OK);
    assert(film_roll_jpeg_preview(directory,1,NULL,&edited)==FILM_OK);
    assert(!memcmp(plain.pixels,edited.pixels,320*240*3));
    film_image_free(&plain);film_image_free(&edited);raw.recipe=film_default_recipe();
    char cache[512];snprintf(cache,sizeof cache,"%s/ROLL0001.F3C",directory);
    FILE *cache_file=fopen(cache,"r+b");assert(cache_file&&fseek(cache_file,80,SEEK_SET)==0);
    int byte=fgetc(cache_file);assert(byte!=EOF&&fseek(cache_file,80,SEEK_SET)==0);fputc(byte^1,cache_file);fclose(cache_file);
    assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_CORRUPT&&!scene.pixels);
    source=(FilmFrame){.recipe=film_default_recipe()};
    format=FILM_RAW10_RGGB;
    assert(film_roll_scene_load(directory,directory,1,&resident_cache,&format,&source)==FILM_CORRUPT);
    assert(!format && !resident_cache.id && !resident_cache.scene.pixels && !source.source.pixels);
    film_frame_free(&source);
    assert(film_roll_decode(directory,directory,1,NULL,NULL)==FILM_OK);
    assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_OK);film_raw_scene_free(&scene);
    struct stat original_info;assert(stat(original,&original_info)==0);
    cache_file=fopen(original,"ab");assert(cache_file);fputc(0,cache_file);fclose(cache_file);
    assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_CORRUPT&&!scene.pixels);
    assert(truncate(original,original_info.st_size)==0);
    assert(film_roll_capture_save(&raw,original,directory,1,&save)==FILM_STATE&&!save.written);
    assert(film_roll_pair_publish(NULL,NULL,directory,1)==FILM_INVALID);
    char refused[512];snprintf(refused,sizeof refused,"%s/ROLL0002.DNG",directory);
    assert(film_roll_capture_save(&native,refused,directory,2,&save)==FILM_UNSUPPORTED&&!save.written);
    assert(access(refused,F_OK)!=0);
    memcpy(refused+strlen(refused)-3,"F3S",3);
    assert(film_roll_capture_save(&raw,refused,directory,2,&save)==FILM_INVALID&&!save.written);
    assert(access(refused,F_OK)!=0);
    uint16_t ids[]={1};notified=0;
    assert(film_roll_prepare_catalog(directory,directory,ids,1,cancel)==FILM_STATE);
    assert(film_roll_prepare_catalog(directory,directory,ids,1,note)==FILM_OK&&notified==1);
    assert(film_roll_jpeg_preview(directory,1,&pair,&image)==FILM_OK);
    assert(image.width==320&&image.height==240);film_image_free(&image);
    assert(film_roll_pair_verify(&raw,&pair)==FILM_OK);
    raw.raw_white=1023;
    assert(film_roll_pair_verify(&raw,&pair)==FILM_OK);
    raw.raw_white=990;
    assert(film_roll_pair_verify(&raw,&pair)==FILM_CORRUPT);
    raw.raw_white=0;
    raw.raw_black[1]=15;
    assert(film_roll_pair_verify(&raw,&pair)==FILM_CORRUPT);
    assert(film_dng_write(original,&raw)==FILM_OK);
    assert(film_roll_decode(directory,directory,1,NULL,NULL)==FILM_OK);
    assert(film_roll_pair_index(directory,1,&pair)==FILM_OK);
    assert(film_roll_pair_verify(&raw,&pair)==FILM_OK);
    FilmRawScene level_scene={0};
    assert(film_raw_frame_scene(&raw,NULL,&level_scene)==FILM_OK);
    assert(film_roll_decode_load(directory,directory,1,&scene)==FILM_OK);
    assert(!memcmp(level_scene.pixels,scene.pixels,192*sizeof(FilmRgb)));
    film_raw_scene_free(&level_scene);film_raw_scene_free(&scene);
    raw.raw_black[1]=0;
    assert(film_roll_pair_verify(&raw,&pair)==FILM_CORRUPT);
    assert(film_dng_write(original,&raw)==FILM_OK);
    assert(film_roll_decode(directory,directory,1,NULL,NULL)==FILM_OK);
    assert(film_roll_pair_index(directory,1,&pair)==FILM_OK);
    raw.source.pixels[0]^=1;
    assert(film_roll_pair_verify(&raw,&pair)==FILM_CORRUPT);
    /* An existing valid JPG/index for an older source is rebuilt. */
    assert(film_dng_write(original,&raw)==FILM_OK);
    assert(film_roll_prepare_catalog(directory,directory,ids,1,note)==FILM_OK);
    assert(film_roll_pair_index(directory,1,&pair)==FILM_OK);
    assert(film_roll_pair_verify(&raw,&pair)==FILM_OK);
    raw.source.pixels[0]^=1;assert(!memcmp(before,raw.source.pixels,sizeof before));
    assert(film_dng_write(original,&raw)==FILM_OK);
    FILE *f=fopen(jpeg,"wb");assert(f);fputs("bad",f);fclose(f);
    assert(film_roll_jpeg_preview(directory,1,&pair,&image)==FILM_CORRUPT&&!image.pixels);
    assert(film_roll_prepare_catalog(directory,directory,ids,1,note)==FILM_OK);
    assert(film_roll_jpeg_preview(directory,1,&pair,&image)==FILM_OK);film_image_free(&image);
    assert(unlink(jpeg)==0); /* Existing index alone must never count as ready. */
    assert(film_roll_prepare_catalog(directory,directory,ids,1,note)==FILM_OK);
    f=fopen(index,"wb");assert(f);fputs("bad",f);fclose(f);
    assert(film_roll_prepare_catalog(directory,directory,ids,1,note)==FILM_OK);
    raw.source.pixels[1]=255;
    assert(film_roll_pair_publish(&raw,NULL,directory,1)==FILM_CORRUPT);
    raw.source.pixels[1]=before[1];
    assert(unlink(original)==0);
    assert(film_roll_capture_save(&raw,original,"build/no-such-preview-directory",1,&save)==FILM_OK);
    assert(save.written&&save.verification_status==FILM_OK&&save.preview_status==FILM_STATE);
    FilmFrame saved={0};assert(film_frame_read(original,&saved)==FILM_OK&&!memcmp(before,saved.source.pixels,sizeof before));film_frame_free(&saved);
    assert(film_roll_capture_save(&raw,"build/no-such-roll-directory/file.DNG",directory,1,&save)==FILM_IO&&!save.written);
    /* Browsing consumes only JPG/index, even when original is unavailable. */
    unlink(original);
    assert(film_roll_jpeg_preview(directory,1,&pair,&image)==FILM_OK);film_image_free(&image);
    assert(film_roll_prepare_catalog(directory,directory,ids,1,note)==FILM_IO);
    film_frame_free(&raw);film_frame_free(&native);unlink(jpeg);unlink(index);unlink(cache);assert(rmdir(directory)==0);
    puts("PASS RAW-only commit, YUYV/F3S rejection, no overwrite, deferred preview, explicit decode/cache parity, corrupt cache rejection, write failure, RAW repair, JPG/index CRC/binding validation, and cancellation");
}
static double range_min=0,range_max=0;
static FilmStatus quantized_mix(unsigned w,unsigned h,const float *planes,float *noise)
{
    size_t count=(size_t)w*h;float scale=0;
    assert(film_grain_gpu_encoding(planes,count,&scale)==FILM_OK);
    for(size_t i=0;i<count;++i){unsigned sum=0;float expected=0;
        for(unsigned c=0;c<3;++c){float v=planes[3*i+c];range_min=fmin(range_min,v);range_max=fmax(range_max,v);
            float code=42+scale*v;assert(code>=1.99f&&code<=82.01f);sum+=(unsigned)lroundf(code);expected+=v;}
        assert(sum<=246);noise[i]=((int)sum-126)/scale;assert(fabsf(noise[i]-expected)<=.4f);
    }
    return FILM_OK;
}
static void yuyv_grain(void)
{
    FilmFrame frame={.recipe=film_default_recipe()};assert(film_mock_capture(&frame)==FILM_OK);assert(frame.source.format==FILM_YUYV);
    FilmGrainTexture texture={0};FILE *f=fopen("build/raw-darkroom-20261116/pan400.f3gt","rb");
    if(f){assert(film_grain_texture_load(f,&texture)==FILM_OK);fclose(f);}
    for(unsigned kind=0;kind<3;++kind){const char *names[]={"fine","medium","coarse"};char path[128];snprintf(path,sizeof path,"romfs/grain/%s.f3g",names[kind]);
        FilmGrainProfile profile;f=fopen(path,"rb");assert(f&&film_grain_profile_load(f,&profile)==FILM_OK);fclose(f);
        FilmDevelopOptions o={.layered_grain=true,.grain=(FilmGrain)kind,.grain_size=1,.grain_shadow=.8f,.grain_mid=1.1f,.grain_highlight=.7f,
            .grain_profile=&profile,.grain_renderer=film_grain_layered_texture,.grain_texture=kind==1&&texture.pixels?&texture:NULL};
        frame.recipe.grain_amount=.5f;FilmDarkroom room={0};
        FilmStatus ps=film_darkroom_preview(&room,&frame,NULL,&o);
        fprintf(stderr,"YUYV grain kind=%u status=%s size=%ux%u recipe=%s\n",kind,film_status_name(ps),frame.source.width,frame.source.height,film_status_name(film_recipe_validate(&frame.recipe)));
        assert(ps==FILM_OK);assert(room.preview.pixels);film_darkroom_discard(&room);
        FilmImage image={0};assert(film_rgb24(&frame.source,frame.recipe.yuv,&image)==FILM_OK);
        FilmLayeredGrain p={.amount=.5f,.size=1,.coarse=kind==0?.2f:kind==2?.8f:.5f,.shadow=.8f,.mid=1.1f,.highlight=.7f,.reference_width=image.width,.seed=UINT32_C(0x9e3779b8)};
        assert(film_grain_layered_mix(&image,&p,&profile,o.grain_texture,quantized_mix)==FILM_OK);film_image_free(&image);
        if(kind==1)for(unsigned photo=2;photo<=4;++photo){
            assert(film_rgb24(&frame.source,frame.recipe.yuv,&image)==FILM_OK);
            p.seed=UINT32_C(1)^(UINT32_C(0x9e3779b9)*photo);
            assert(film_grain_layered_mix(&image,&p,&profile,o.grain_texture,quantized_mix)==FILM_OK);film_image_free(&image);
        }
    }
    float tail[]={-7,2,1,6,-1,.2f};float scale=0;
    assert(film_grain_gpu_encoding(tail,2,&scale)==FILM_OK&&scale<8);

    film_grain_texture_free(&texture);film_frame_free(&frame);
    printf("PASS YUYV actual darkroom Fine/Medium/Coarse grain and bounded GPU encoding; field range %.3f..%.3f\n",range_min,range_max);
}
static void copy_source(const char *input,const char *output)
{
    FILE *in=fopen(input,"rb"),*out=fopen(output,"wb");
    assert(in&&out);
    uint8_t bytes[4096];size_t n;
    while((n=fread(bytes,1,sizeof bytes,in)))assert(fwrite(bytes,1,n,out)==n);
    assert(!ferror(in)&&fclose(in)==0&&fclose(out)==0);
}

static void same_number_distinct_rolls(void)
{
    char a[]="/tmp/film-roll-a-XXXXXX",b[]="/tmp/film-roll-b-XXXXXX";
    assert(mkdtemp(a)&&mkdtemp(b));
    char path[128];
    const char *data="datasets/darkroom-engine/dev-fixtures/data/rolls";
    snprintf(path,sizeof path,"%s/ROLL0001.DNG",a);char first[128];
    snprintf(first,sizeof first,"%s/ROLL0001.DNG",data);copy_source(first,path);
    snprintf(path,sizeof path,"%s/ROLL0001.DNG",b);
    snprintf(first,sizeof first,"%s/ROLL0008.DNG",data);copy_source(first,path);
    FilmRollScene resident={0};
    assert(film_roll_scene_decode(b,b,1,&resident)==FILM_OK);
    assert(film_roll_scene_decode(a,a,1,&resident)==FILM_OK);
    FilmFrame frame={.recipe=film_default_recipe()};
    FilmPixelFormat format;
    assert(film_roll_scene_load(a,a,1,&resident,&format,&frame)==FILM_OK);
    size_t size=(size_t)resident.scene.width*resident.scene.height*sizeof *resident.scene.pixels;
    void *copy=malloc(size);assert(copy);
    memcpy(copy,resident.scene.pixels,size);
    film_frame_free(&frame);
    assert(film_roll_scene_load(b,b,1,&resident,&format,&frame)==FILM_OK);
    assert(format==FILM_RAW10_RGGB&&strcmp(resident.originals,a)&&memcmp(copy,resident.scene.pixels,size));
    film_frame_free(&frame);
    assert(film_roll_scene_load(a,a,1,&resident,&format,&frame)==FILM_OK);
    assert(format==FILM_RAW10_RGGB&&!memcmp(copy,resident.scene.pixels,size));
    film_frame_free(&frame);
    film_roll_scene_discard(&resident);free(copy);
    const char *extensions[]={"DNG","F3C","F3I","JPG"};
    for(unsigned i=0;i<4;++i){
        snprintf(path,sizeof path,"%s/ROLL0001.%s",a,extensions[i]);assert(unlink(path)==0);
        snprintf(path,sizeof path,"%s/ROLL0001.%s",b,extensions[i]);assert(unlink(path)==0);
    }
    assert(rmdir(a)==0&&rmdir(b)==0);
    puts("PASS resident isolation for Roll A/B/A at the same photo number");
}

static void canvas_observe(const FilmDevelopCanvas *canvas,void *context)
{
    uint64_t *hash=context;*hash=UINT64_C(14695981039346656037);
    for(size_t i=0;i<(size_t)canvas->width*canvas->height*3;++i)
        *hash=(*hash^canvas->pixels[i])*UINT64_C(1099511628211);
}

static void cold_and_warm_render(const FilmRawScene *fresh,const FilmRawScene *cached)
{
    FilmDarkroomPreset settings=film_darkroom_preset_default();
    FilmDarkroom a={0},b={0};
    FilmFrame input={0};
    FilmDevelopOptions options={0};
    uint64_t first=0;
    /* A/B/A: changing a creative recipe must not contaminate the ungraded
     * RGB float scene already resident for a photo. */
    for(unsigned phase=0;phase<3;++phase){
        settings.recipe.input_tone.value[FILM_TONE_EV]=phase==1?1.27f:-.63f;
        settings.recipe.tone.value[FILM_TONE_SATURATION]=phase==1?.58f:-.28f;
        settings.recipe.white_balance=phase==1?(FilmWhiteBalance){4900,4,-2}:(FilmWhiteBalance){7000,-3,2};
        settings.raw_local=phase==1?.74f:0;
        settings.halation=phase==1;
        assert(film_darkroom_prepare(&settings,cached,NULL,&input.recipe,&options)==FILM_OK);
        uint64_t ca=0,cb=0;
        assert(film_darkroom_render_output_observed(&a,&input,fresh,NULL,&options,canvas_observe,&ca)==FILM_OK);
        assert(film_darkroom_render_output_observed(&b,&input,cached,NULL,&options,canvas_observe,&cb)==FILM_OK);
        assert(ca && ca==cb);
        size_t bytes=film_image_bytes(a.preview.width,a.preview.height,a.preview.format);
        assert(bytes&&a.preview.width==b.preview.width&&a.preview.height==b.preview.height);
        assert(!memcmp(a.preview.pixels,b.preview.pixels,bytes));
        if(!phase)first=ca;
        else if(phase==1)assert(first!=ca);
        else assert(first==ca);
    }
    film_darkroom_discard(&a);film_darkroom_discard(&b);
}

static void real_source_identity(void)
{
    char temp[]="/tmp/film-source-binding-XXXXXX"; char *dir=mkdtemp(temp);
    assert(dir);
    const char *data="datasets/darkroom-engine/dev-fixtures/data/rolls";
    double cold_seconds=0;
    for(unsigned id=1;id<=8;++id){
        char fixture[156],original[156],derived[156];
        snprintf(fixture,sizeof fixture,"%s/ROLL%04u.DNG",data,id);
        snprintf(original,sizeof original,"%s/ROLL%04u.DNG",dir,id);
        copy_source(fixture,original);
        FilmRawScene fresh={0},disk={0}; FilmFrame frame={0};
        assert(film_roll_decode(dir,dir,id,&fresh,NULL)==FILM_OK);
        clock_t start=clock();
        assert(film_roll_decode_load(dir,dir,id,&disk)==FILM_OK);
        cold_seconds+=(double)(clock()-start)/CLOCKS_PER_SEC;
        size_t size=(size_t)fresh.width*fresh.height*sizeof *fresh.pixels;
        assert(fresh.width==640&&fresh.height==480&&disk.width==fresh.width&&disk.height==fresh.height);
        assert(!memcmp(fresh.pixels,disk.pixels,size));
        FilmRollScene resident={0};
        FilmFrame loaded={.recipe=film_default_recipe()}; FilmPixelFormat format=0;
        assert(film_roll_scene_load(dir,dir,id,&resident,&format,&loaded)==FILM_OK&&format==FILM_RAW10_RGGB);
        assert(!memcmp(disk.pixels,resident.scene.pixels,size));
        cold_and_warm_render(&fresh,&resident.scene);
        assert(!memcmp(disk.pixels,resident.scene.pixels,size));
        film_roll_scene_discard(&resident);film_frame_free(&loaded);
        film_raw_scene_free(&disk);

        struct stat st,edited; assert(stat(original,&st)==0);
#ifdef __APPLE__
        struct timespec times[]={st.st_atimespec,st.st_mtimespec};
#else
        struct timespec times[]={st.st_atim,st.st_mtim};
#endif
        FILE *f=fopen(original,"r+b");uint8_t header[512];
        assert(f&&fread(header,1,sizeof header,f)==sizeof header);
        /* WhiteLevel is inline and outside RawImageDigest. Mutate a real RAW
         * dependency while making changes to neither file size nor mtime. */
        unsigned tags=header[8]|(unsigned)header[9]<<8,white_offset=0;
        assert(tags<=40);
        for(unsigned k=0;k<tags;++k){
            unsigned e=10+12*k;
            if((header[e]|(unsigned)header[e+1]<<8)==50717)white_offset=e+8;
        }
        assert(white_offset&&header[white_offset]==255&&header[white_offset+1]==3);
        assert(fseek(f,(long)white_offset,SEEK_SET)==0&&fputc(254,f)!=EOF&&fclose(f)==0);
        assert(utimensat(AT_FDCWD,original,times,0)==0);
        assert(stat(original,&edited)==0&&edited.st_size==st.st_size&&edited.st_mtime==st.st_mtime);
        assert(film_roll_decode_load(dir,dir,id,&disk)==FILM_CORRUPT&&!disk.pixels);
        assert(film_roll_decode(dir,dir,id,NULL,NULL)==FILM_OK);
        assert(film_roll_decode_load(dir,dir,id,&disk)==FILM_OK);
        assert(film_frame_read(original,&frame)==FILM_OK&&frame.raw_white==1022);
        assert(memcmp(fresh.pixels,disk.pixels,size));
        film_raw_scene_free(&fresh);
        assert(film_raw_frame_scene(&frame,NULL,&fresh)==FILM_OK);
        assert(!memcmp(fresh.pixels,disk.pixels,size));
        film_frame_free(&frame);film_raw_scene_free(&fresh);film_raw_scene_free(&disk);
        assert(unlink(original)==0);
        const char *ext[]={"F3C","F3I","JPG"};
        for(unsigned i=0;i<3;++i){
            snprintf(derived,sizeof derived,"%s/ROLL%04u.%s",dir,id,ext[i]);
            assert(unlink(derived)==0);
        }
    }
    assert(rmdir(dir)==0);
    puts("PASS 8 full-size real DNGs cold/retained A/B/A: RGB16 and RGB24 agree at both points");
    printf("PASS F3C identical-mtime source changes and exact cold refresh on 8 real DNGs (cold read CPU %.2f ms/frame)\n",cold_seconds*125);
}
int main(void){preview();raw_cluster_decode();real_source_identity();same_number_distinct_rolls();yuyv_grain();return 0;}
