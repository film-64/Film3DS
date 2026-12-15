#include "film.h"
#include "lut_catalog.h"
#include "debug_mode.h"
#include "camera_stop.h"
#include "camera_receive.h"
#include "platform_camera.h"
#include "darkroom.h"
#include "../source/storage/storage_internal.h"
#include <assert.h>
#include <dirent.h>
#include <jpeglib.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
static void write_text(const char *name,const char *text){FILE *f=fopen(name,"wb");assert(f);assert(fputs(text,f)>=0);assert(!fclose(f));}
static void dng(void)
{
    FilmFrame raw={.recipe=film_default_recipe(),.camera=1,.captured_at=1700000000};assert(film_image_alloc(&raw.source,640,480,FILM_RAW10_RGGB)==FILM_OK);
    for(unsigned i=0;i<640*480;++i){unsigned value=(i*13+i/640)%1024;raw.source.pixels[2*i]=value>>2;raw.source.pixels[2*i+1]=value&3;}
    const char *name="build/standard-sensor.DNG";unlink(name);
    assert(film_dng_write("scheduler_decision:admitted",name,&raw)==FILM_STATE&&access(name,F_OK));
    assert(film_dng_write_new(name, &raw) == FILM_OK);
    assert(film_dng_verify_original(name, &raw) == FILM_OK);
    raw.source.pixels[1] ^= 1;
    assert(film_dng_verify_original(name, &raw) == FILM_CORRUPT);
    assert(film_dng_write_new(name, &raw) == FILM_STATE);
    raw.source.pixels[1] ^= 1;
    assert(film_dng_verify_original(name, &raw) == FILM_OK);
    FilmFrame copy={0};assert(film_frame_read(name,&copy)==FILM_OK);
    assert(copy.source.width==640&&copy.source.height==480&&copy.source.format==FILM_RAW10_RGGB);
    assert(!memcmp(copy.source.pixels,raw.source.pixels,614400));film_frame_free(&copy);
    FILE *f=fopen(name,"rb+");assert(f&&fseek(f,2048+20,SEEK_SET)==0);int byte=fgetc(f);assert(byte>=0&&fseek(f,-1,SEEK_CUR)==0);fputc(byte^1,f);fclose(f);
    assert(film_frame_read(name,&copy)==FILM_CORRUPT&&!copy.source.pixels);
    assert(film_dng_verify_original(name, &raw) == FILM_CORRUPT);
    assert(film_dng_write("film-dng-write/v1",name,&raw)==FILM_OK);
    assert(!memcmp(raw.shot_wb,(uint8_t[3]){0},3));
    memset(raw.shot_wb,128,3);
    assert(film_dng_verify_original(name,&raw)==FILM_CORRUPT);
    raw.shot_ccm[0]=raw.shot_ccm[4]=raw.shot_ccm[8]=256;
    raw.shot_ccm[1]=-256;
    assert(film_dng_write("film-dng-write/v1",name,&raw)==FILM_INVALID);
    raw.shot_ccm[1]=-1;
    assert(film_dng_write("film-dng-write/v1",name,&raw)==FILM_OK);
    assert(film_dng_verify_original(name,&raw)==FILM_OK);
    raw.shot_ccm[1]=-2;
    assert(film_dng_verify_original(name,&raw)==FILM_CORRUPT);
    FILE *ccm_file=fopen(name,"rb+");assert(ccm_file);
    unsigned char header[2048];
    assert(fread(header,1,sizeof header,ccm_file)==sizeof header);
    size_t at=512;
    while(at+20<sizeof header&&memcmp(header+at,"Film3DS ISP1 ",13))at++;
    assert(at+20<sizeof header&&!fseek(ccm_file,at+16,SEEK_SET));
    assert(fputc('1',ccm_file)=='1'&&!fclose(ccm_file));
    assert(film_frame_read(name,&copy)==FILM_CORRUPT&&!copy.source.pixels);
    memset(raw.shot_ccm,0,sizeof raw.shot_ccm);
    raw.shot_wb[1]=0;
    assert(film_dng_write("film-dng-write/v1",name,&raw)==FILM_INVALID);
    memset(raw.shot_wb,0,3);
    assert(film_dng_write("film-dng-write/v1",name,&raw)==FILM_OK);
    raw.raw_white=980;
    assert(film_dng_verify_original(name,&raw)==FILM_CORRUPT);
    raw.raw_white=0;
    raw.raw_black[2]=7;
    assert(film_dng_verify_original(name,&raw)==FILM_CORRUPT);
    raw.raw_black[2]=0;
    raw.source.pixels[1]=4;assert(film_dng_write("film-dng-write/v1","build/invalid-sensor.DNG",&raw)==FILM_CORRUPT&&access("build/invalid-sensor.DNG",F_OK));
    film_frame_free(&raw);
    puts("PASS standard DNG lossless samples, digest corruption rejection, no fake proof, no partial file");
}
static void interrupted_dng(void)
{
    char directory[] = "build/dng-write-fault.XXXXXX";
    assert(mkdtemp(directory));
    char path[96];
    snprintf(path, sizeof path, "%s/ROLL0001.DNG", directory);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        /* Allow the header but force an I/O failure while streaming samples. */
        struct rlimit limit = {4096,4096};
        if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR || setrlimit(RLIMIT_FSIZE, &limit) == -1) _exit(2);
        FilmFrame raw = {0};
        if (film_image_alloc(&raw.source, 640, 480, FILM_RAW10_RGGB) != FILM_OK) _exit(3);
        memset(raw.source.pixels, 0, 614400);
        FilmRollSaveResult result;
        FilmStatus status = film_roll_capture_save("film-roll-capture-save/v1", &raw, path, directory, 1, &result);
        film_frame_free(&raw);
        _exit(status == FILM_IO && !result.written && result.verification_status != FILM_OK ? 0 : 4);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(access(path, F_OK) != 0 && rmdir(directory) == 0); /* Also no stale temporary. */
    puts("PASS interrupted DNG stream reports I/O failure and leaves no original or temporary");
}

static void cubes(void)
{
    char root[]="build/cubes.XXXXXX";int temporary=mkstemp(root);assert(temporary>=0);close(temporary);assert(!unlink(root)&&!mkdir(root,0700));char packed[512],sd[512],name[768];
    snprintf(packed,sizeof packed,"%s/packed",root);snprintf(sd,sizeof sd,"%s/sd",root);assert(!mkdir(packed,0700)&&!mkdir(sd,0700));
    for(unsigned i=0;i<70;++i){snprintf(name,sizeof name,"%s/%03u.CUBE",sd,i);write_text(name,"LUT_3D_SIZE 2\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n");}
    char long_name[130];memset(long_name,'x',sizeof long_name);memcpy(long_name+124,".cube",6);snprintf(name,sizeof name,"%s/%s",sd,long_name);write_text(name,"long-name visible");
    FilmLookCatalog c={0};assert(film_lut_catalog_scan("unknown",sd,&c)==FILM_STATE);
    assert(film_lut_catalog_scan("film-lut-catalog/v1",sd,&c)==FILM_OK&&c.count==71);
    assert(!strcmp(c.looks[0].name,"000.CUBE"));assert(strlen(c.looks[70].key)<64&&!strcmp(c.looks[70].name,long_name));film_lut_catalog_free(&c);
    /* A current .3dsx does not ship romfs:/luts/. Existing SD LUTs survive
     * this case and remain discoverable on the next startup scan. */
    char missing[512];snprintf(missing,sizeof missing,"%s/no-bundled-luts",root);
    unsigned installed=99;
    assert(film_lut_install_missing("film-lut-install/v1",missing,sd,&installed)==FILM_OK&&!installed);
    assert(film_lut_catalog_scan("film-lut-catalog/v1",sd,&c)==FILM_OK&&c.count==71);
    film_lut_catalog_free(&c);
    snprintf(name,sizeof name,"%s/000.CUBE",sd);FILE *existing=fopen(name,"rb");
    assert(existing&&fgetc(existing)=='L');fclose(existing);
    snprintf(name,sizeof name,"%s/000.CUBE",packed);write_text(name,"do not overwrite user file");
    snprintf(name,sizeof name,"%s/new.cube",packed);write_text(name,"plain cube only");installed=0;
    assert(film_lut_install_missing("unknown",packed,sd,&installed)==FILM_STATE);
    assert(film_lut_install_missing("film-lut-install/v1",packed,sd,&installed)==FILM_OK&&installed==1);
    assert(film_lut_install_missing("film-lut-install/v1",packed,sd,&installed)==FILM_OK&&!installed);
    snprintf(name,sizeof name,"%s/000.CUBE",sd);FILE *f=fopen(name,"rb");assert(f&&fgetc(f)=='L');fclose(f);
    for(unsigned k=0;k<2;++k){const char *folder=k?sd:packed;DIR *dir=opendir(folder);assert(dir);struct dirent *e;while((e=readdir(dir)))if(e->d_name[0]!='.'){snprintf(name,sizeof name,"%s/%s",folder,e->d_name);assert(!unlink(name));}closedir(dir);assert(!rmdir(folder));}assert(!rmdir(root));
    puts("PASS standalone CUBE catalog, no-ROMFS preservation, case-insensitive extension, >64 files, long names, missing-only installation, no private profiles");
}
static void generic_cube(void)
{
    FILE *f=tmpfile();assert(f);fputs("TITLE \"Plain 32\"\nLUT_3D_SIZE 32\n",f);
    for(unsigned b=0;b<32;++b)for(unsigned g=0;g<32;++g)for(unsigned r=0;r<32;++r)fprintf(f,"%.8f %.8f %.8f\n",r/31.f,g/31.f,b/31.f);
    rewind(f);FilmLut lut={0};assert(film_lut_load(f,&lut,NULL)==FILM_OK&&lut.size==32);fclose(f);
    FilmFrame frame={.recipe=film_default_recipe()};strcpy(frame.recipe.lut_id,"Open.cube");
    assert(film_image_alloc(&frame.source,8,6,FILM_RGB24)==FILM_OK);memset(frame.source.pixels,64,8*6*3);
    FilmImage result={0};assert(film_develop_with_options(&frame,&lut,NULL,&result)==FILM_OK);
    assert(result.pixels[0]>=63&&result.pixels[0]<=65);film_image_free(&result);film_frame_free(&frame);film_lut_free(&lut);
    puts("PASS standard 32-point CUBE without f3p through actual develop pipeline");
}
typedef struct {unsigned stops,clears,polls,delays;bool stuck,stop_error,clear_error,read_error;} Stop;
static FilmStatus stop_io(void *v){Stop *s=v;++s->stops;return s->stop_error?FILM_DEVICE:FILM_OK;}
static FilmStatus clear_io(void *v){Stop *s=v;++s->clears;return s->clear_error?FILM_DEVICE:FILM_OK;}
static FilmStatus busy_io(void *v,bool *busy){Stop *s=v;++s->polls;*busy=s->stuck||s->polls<3;return s->read_error?FILM_CORRUPT:FILM_OK;}
static void delay_io(void *v,unsigned ms){assert(ms==10);++((Stop *)v)->delays;}
static void safe_stop(void)
{
    Stop s={0};bool safe=true;FilmCameraStopIo io={&s,stop_io,clear_io,busy_io,delay_io};
    assert(film_camera_stop_transaction("scheduler_decision:admitted",io,&safe)==FILM_STATE&&!safe&&!s.stops);
    assert(film_camera_stop_transaction("film-camera-stop/v1",io,&safe)==FILM_OK&&safe&&s.stops==1&&s.clears==1&&s.polls==3);
    s=(Stop){.stuck=true};assert(film_camera_stop_transaction("film-camera-stop/v1",io,&safe)==FILM_DEVICE&&!safe&&s.polls==20&&s.delays==19);
    s=(Stop){.stop_error=true};assert(film_camera_stop_transaction("film-camera-stop/v1",io,&safe)==FILM_DEVICE&&!safe);
    s=(Stop){.clear_error=true};assert(film_camera_stop_transaction("film-camera-stop/v1",io,&safe)==FILM_DEVICE&&!safe);
    s=(Stop){.read_error=true};assert(film_camera_stop_transaction("film-camera-stop/v1",io,&safe)==FILM_CORRUPT&&!safe&&s.polls==1);
    puts("PASS bounded camera idle proof, stop/clear/read faults, no DMA release without proof and no recapture");
}
static void raw_only_shutter(void)
{
    FilmCamera camera={.initialized=true,.sensor=FILM_CAMERA_REAR1,.exposure_mode=FILM_EXPOSURE_NATIVE_AE};
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    film_camera_raw_invalidate(&camera);
    camera.raw_preparation.state=FILM_RAW_READY;camera.raw_preparation.status=FILM_OK;
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    camera.ae_window_applied = true;
    camera.native_ae_level = FILM_EXPOSURE_MAX + 1;
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    camera.native_ae_level = 0;
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_OK);
    assert(film_camera_raw_shutter_check("scheduler_decision:admitted",&camera)==FILM_STATE);
    assert(film_camera_raw_shutter_check("film-camera-shutter-pair/v1",&camera)==FILM_STATE);
    camera.initialized=false;assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    camera.initialized=true;camera.sensor=FILM_CAMERA_FRONT;
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_UNSUPPORTED);
    camera.sensor=FILM_CAMERA_REAR2;assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_UNSUPPORTED);
    camera.sensor=FILM_CAMERA_REAR1;camera.exposure_mode=FILM_EXPOSURE_MANUAL;
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    camera.exposure_requested=true;camera.exposure.active=camera.exposure.saved_valid=camera.exposure.ready=true;
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_OK);
    uint32_t epoch=camera.raw_epoch;film_camera_raw_invalidate(&camera);
    assert(camera.raw_epoch!=epoch&&camera.raw_preparation.state==FILM_RAW_UNPREPARED);
    assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    camera.raw_preparation.state=FILM_RAW_READY;camera.raw_preparation.status=FILM_OK;
    camera.exposure.failed=true;assert(film_camera_raw_shutter_check("film-camera-shutter-raw/v1",&camera)==FILM_STATE);
    puts("PASS RAW-only shutter: closed camera, unsupported sensors, unready/failed Manual and retired/fake sources reject without native fallback");
}
typedef struct {unsigned waits,polls,delays;uint64_t clock;bool never,wait_error,read_error,immediate;} Receive;
static FilmStatus event_wait(void *v,unsigned ms){Receive *r=v;++r->waits;assert(ms==1500);return r->wait_error?FILM_DEVICE:FILM_OK;}
static FilmStatus event_finished(void *v,bool *done){Receive *r=v;++r->polls;*done=!r->never&&(r->immediate||r->polls>=3);return r->read_error?FILM_CORRUPT:FILM_OK;}
static uint64_t event_now(void *v){return ((Receive *)v)->clock;}
static void event_delay(void *v,unsigned ms){Receive *r=v;assert(ms==1);++r->delays;r->clock+=ms;}
static void receive_completion(void)
{
    Receive r={0};FilmCameraReceiveIo io={&r,event_wait,event_finished,event_now,event_delay};
    assert(film_camera_receive_complete("unknown",io)==FILM_STATE&&!r.waits);
    assert(film_camera_receive_complete("film-camera-receive-complete/v1",io)==FILM_OK&&r.waits==1&&r.polls==3&&r.delays==2);
    /* Manual startup regression: first seed is complete immediately; the
     * next event precedes its finished flag. Both must finish without rearm. */
    r=(Receive){.immediate=true};
    assert(film_camera_receive_complete("film-camera-receive-complete/v1",io)==FILM_OK&&r.waits==1&&r.polls==1&&!r.delays);
    r=(Receive){0};
    bool legacy_finished=true;
    assert(event_wait(&r,1500)==FILM_OK&&event_finished(&r,&legacy_finished)==FILM_OK&&!legacy_finished);
    /* The deployed one-read branch rejects this exact transition. */
    r=(Receive){0};
    assert(film_camera_receive_complete("film-camera-receive-complete/v1",io)==FILM_OK&&r.waits==1&&r.polls==3&&r.delays==2);
    r=(Receive){.never=true};assert(film_camera_receive_complete("film-camera-receive-complete/v1",io)==FILM_DEVICE&&r.waits==1&&r.polls==1501&&r.delays==1500);
    r=(Receive){.wait_error=true};assert(film_camera_receive_complete("film-camera-receive-complete/v1",io)==FILM_DEVICE&&r.waits==1&&!r.polls);
    r=(Receive){.read_error=true};assert(film_camera_receive_complete("film-camera-receive-complete/v1",io)==FILM_CORRUPT&&r.waits==1&&r.polls==1&&!r.delays);
    puts("PASS receive event plus actual finished proof, transient false waits same frame, bounded timeout, no rearm/recapture and read fault rejection");
}
static void gesture(void)
{
    FilmDebugMode state={0};unsigned keys[]={1,1,2,2,4,4,8,8};
    for(unsigned round=0;round<2;++round){for(unsigned i=0;i<8;++i)assert(film_debug_mode_key(&state,keys[i])==(i==7));assert(state.debug_mode==(round==0));}
    for(unsigned i=0;i<7;++i)assert(!film_debug_mode_key(&state,keys[i]));assert(!film_debug_mode_key(&state,FILM_DEBUG_OTHER));assert(!state.debug_mode);
    assert(!film_debug_mode_key(&state,0));assert(!film_debug_mode_key(NULL,1));
    puts("PASS AABB up-up down-down debug ON/OFF and malformed gesture rejection");
}
static void write_checked_preset(const char *path, unsigned char *record, size_t n)
{
    uint32_t crc=UINT32_MAX;
    for (size_t i=0;i<n-4;i++) {
        crc^=record[i];
        for (unsigned j=0;j<8;j++) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    for (unsigned i=0;i<4;i++) record[n-4+i]=(unsigned char)(~crc>>(8*i));
    FILE *file=fopen(path,"wb");assert(file && fwrite(record,1,n,file)==n && !fclose(file));
}

static void retired_isp_presets(const char *path)
{
    FilmDarkroomPreset preset=film_darkroom_preset_default(), readback={0};
    FilmPresetWriteDetail detail;
    preset.recipe.white_balance.kelvin=4200;
    assert(film_darkroom_preset_write(path,&preset,&detail)==FILM_OK);
    unsigned char record[1024];
    FILE *file=fopen(path,"rb");assert(file);
    size_t n=fread(record,1,sizeof record,file);
    assert(n>48 && n<sizeof record && feof(file) && !fclose(file));
    for (unsigned id=1;id<=4;id++) {
        if (id==FILM_CCM_TRIAL) continue;
        preset.raw_calibration=id;
        assert(film_darkroom_preset_write(path,&preset,&detail)==FILM_INVALID);
        /* F3DP has a 48-byte options trailer including its CRC. */
        record[n-48+2]=id;
        write_checked_preset(path, record, n);
        FilmStatus status=film_darkroom_preset_read(path,&readback);
        if (id==4) assert(status==FILM_CORRUPT);
        else assert(status==FILM_OK && readback.raw_calibration==0 &&
                    readback.recipe.white_balance.kelvin==4200);
    }
    record[n-48+2]=0;
    /* A valid checksum cannot make out-of-range or NaN options valid. */
    for (unsigned field=0;field<10;field++) {
        unsigned char *value=record+n-44+4*field, saved[4];
        memcpy(saved,value,4);
        memset(value,0xff,4);
        write_checked_preset(path,record,n);
        assert(film_darkroom_preset_read(path,&readback)==FILM_CORRUPT);
        memcpy(value,saved,4);
    }
    memset(record+n-44,0,4);
    write_checked_preset(path,record,n);
    assert(film_darkroom_preset_read(path,&readback)==FILM_CORRUPT);
    assert(!unlink(path));
}

static void darkroom_preset_smoke(void)
{
    char directory[] = "build/preset-smoke.XXXXXX";
    assert(mkdtemp(directory));
    char preset_file[96], alternate[96], jpeg_file[96];
    snprintf(preset_file, sizeof preset_file, "%s/preset-2.f3dp", directory);
    snprintf(alternate, sizeof alternate, "%s/preset-2.f3dp.bak", directory);
    snprintf(jpeg_file, sizeof jpeg_file, "%s/R0101-0001.JPG", directory);
    retired_isp_presets(preset_file);
    FilmDarkroomPreset preset = film_darkroom_preset_default(), readback = {0};
    FilmPresetWriteDetail detail;
    assert(film_darkroom_preset_read(preset_file, &readback) == FILM_OK);
    assert(film_darkroom_preset_is_default(&readback));
    assert(film_darkroom_preset_write(preset_file, &preset, &detail) == FILM_OK);
    assert(film_darkroom_preset_read(preset_file, &readback) == FILM_OK);
    assert(film_darkroom_preset_is_default(&readback) && access(jpeg_file, F_OK) != 0);
    preset.raw_calibration=4;
    assert(film_darkroom_preset_write(preset_file,&preset,&detail)==FILM_INVALID);
    preset.raw_calibration=FILM_CCM_TRIAL;
    preset.recipe.grain_seed=film_grain_seed(23,123,7);
    assert(preset.recipe.grain_seed!=film_grain_seed(23,124,7));
    assert(preset.recipe.grain_seed!=film_grain_seed(23,123,8));
    assert(!film_darkroom_preset_is_default(&preset));
    preset.recipe.white_balance = (FilmWhiteBalance){4200, 2, -1};
    preset.grain_size = 1.5f;
    assert(film_darkroom_preset_write(preset_file, &preset, &detail) == FILM_OK);
    assert(film_darkroom_preset_read(preset_file, &readback) == FILM_OK);
    assert(!film_darkroom_preset_is_default(&readback) && readback.recipe.white_balance.kelvin == 4200 &&
           readback.recipe.white_balance.red == 2 && readback.recipe.white_balance.blue == -1 &&
           readback.recipe.grain_seed==preset.recipe.grain_seed &&
           readback.raw_calibration == FILM_CCM_TRIAL && readback.grain_size == 1.5f && access(jpeg_file, F_OK) != 0);
    write_text(alternate, "interrupted record");
    assert(film_darkroom_preset_read(preset_file, &readback) == FILM_OK && film_darkroom_preset_is_default(&readback));
    assert(film_darkroom_preset_write(preset_file, &preset, &detail) == FILM_OK);
    preset.recipe.white_balance.kelvin = 5100;
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        struct rlimit limit = {32,32};
        if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR || setrlimit(RLIMIT_FSIZE, &limit) == -1) _exit(2);
        FilmStatus saved = film_darkroom_preset_write(preset_file, &preset, &detail);
        _exit(saved == FILM_IO && detail.system_error != 0 &&
              (!strcmp(detail.preset_write_stage, "write") || !strcmp(detail.preset_write_stage, "close")) ? 0 : 3);
    }
    int child_status;
    assert(waitpid(child, &child_status, 0) == child && WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0);
    assert(film_darkroom_preset_read(preset_file, &readback) == FILM_OK && readback.recipe.white_balance.kelvin == 4200);
    assert(film_darkroom_preset_write(preset_file, &preset, &detail) == FILM_OK);
    assert(film_darkroom_preset_read(preset_file, &readback) == FILM_OK && readback.recipe.white_balance.kelvin == 5100);
    FilmFrame frame = {.recipe=readback.recipe};
    frame.recipe.scale = FILM_200;
    assert(film_image_alloc(&frame.source, 640, 480, FILM_RAW10_RGGB) == FILM_OK);
    for (unsigned i = 0; i < 640 * 480; ++i) {
        frame.source.pixels[2 * i] = 96;
        frame.source.pixels[2 * i + 1] = 0;
    }
    FilmRawScene scene = {0};
    FilmDarkroom room = {0};
    FilmImage preview = {0};
    assert(film_raw_frame_scene(&frame, NULL, &scene) == FILM_OK);
    assert(film_darkroom_scene_preview(&room, &scene, &frame.recipe, NULL, NULL) == FILM_OK);
    assert(room.preview.width == 1280 && room.preview.height == 960);
    assert(film_jpeg_write_new(jpeg_file, &room.preview, 92) == FILM_OK);
    assert(film_darkroom_finish(&room, true, jpeg_file) == FILM_STATE);
    assert(film_roll_export_preview(jpeg_file, &preview) == FILM_OK);
    assert(preview.width == 640 && preview.height == 480);
    film_image_free(&preview);
    assert(film_roll_export_thumbnail(jpeg_file, &preview) == FILM_OK);
    assert(preview.width == 160 && preview.height == 120); /* JPEG's largest supported reduction is 1/8. */
    film_raw_scene_free(&scene);
    film_frame_free(&frame);
    film_image_free(&preview);
    assert(unlink(preset_file) == 0 && unlink(alternate) == 0 && unlink(jpeg_file) == 0 && rmdir(directory) == 0);
    puts("PASS first preset save, overwrite, recovery after CRC or SD write failure, then reopen and export");
}

static void verify_darkroom_jpeg(const char *path)
{
    FILE *file = fopen(path, "rb");
    assert(file);
    struct jpeg_error_mgr error;
    struct jpeg_decompress_struct jpeg = {.err = jpeg_std_error(&error)};
    jpeg_create_decompress(&jpeg);
    jpeg_stdio_src(&jpeg, file);
    assert(jpeg_read_header(&jpeg, TRUE) == JPEG_HEADER_OK);
    assert(jpeg.data_precision == 8 && jpeg.num_components == 3);
    for (int c = 0; c < jpeg.num_components; ++c) {
        jpeg_component_info component = jpeg.comp_info[c];
        assert(component.h_samp_factor == 1 && component.v_samp_factor == 1);
        const JQUANT_TBL *table = jpeg.quant_tbl_ptrs[component.quant_tbl_no];
        assert(table);
        for (unsigned i = 0; i < DCTSIZE2; ++i) assert(table->quantval[i] == 1);
    }
    jpeg_destroy_decompress(&jpeg);
    assert(fclose(file) == 0);
}

static void export_current_color_without_preview(void)
{
    char directory[] = "build/export-color.XXXXXX";
    assert(mkdtemp(directory));
    char plus[96], neutral[96];
    snprintf(plus, sizeof plus, "%s/R0001-0001.JPG", directory);
    snprintf(neutral, sizeof neutral, "%s/R0001-0002.JPG", directory);
    FilmRgb pixels[16*12];
    for (unsigned i = 0; i < 16*12; ++i) pixels[i] = (FilmRgb){.62f,.21f,.09f};
    FilmRawScene scene = {16,12,pixels};
    FilmFrame frame = {.recipe=film_default_recipe()};
    frame.recipe.jpeg_quality = 40; /* A saved legacy recipe cannot lower the darkroom export quality. */
    FilmDarkroom room = {0};
    assert(film_darkroom_adjust(&frame.recipe, DARKROOM_SATURATION, 1));
    assert(film_darkroom_adjust(&frame.recipe, DARKROOM_SATURATION, 1));
    assert(film_darkroom_render_output("film-darkroom-output-render/v1", &room, &frame, &scene, NULL, NULL) == FILM_OK);
    assert(film_darkroom_finish(&room, true, plus) == FILM_OK);
    assert(film_darkroom_adjust(&frame.recipe, DARKROOM_SATURATION, -1));
    assert(film_darkroom_adjust(&frame.recipe, DARKROOM_SATURATION, -1));
    assert(!room.preview.pixels && frame.recipe.tone.value[FILM_TONE_SATURATION] == 0);
    assert(film_darkroom_render_output("film-darkroom-output-render/v1", &room, &frame, &scene, NULL, NULL) == FILM_OK);
    assert(film_darkroom_finish(&room, true, neutral) == FILM_OK);
    verify_darkroom_jpeg(plus);
    verify_darkroom_jpeg(neutral);
    FilmImage a = {0}, b = {0};
    assert(film_roll_export_preview(plus, &a) == FILM_OK && film_roll_export_preview(neutral, &b) == FILM_OK);
    assert(a.pixels[0] - a.pixels[2] > b.pixels[0] - b.pixels[2]);
    film_image_free(&a);
    film_image_free(&b);
    assert(unlink(plus)==0 && unlink(neutral)==0 && rmdir(directory)==0);
    puts("PASS explicit RAW export uses current Color, JPEG quality 100 and 4:4:4 even with a legacy recipe");
}

int main(void){dng(); interrupted_dng();cubes();generic_cube();gesture();safe_stop();raw_only_shutter();receive_completion();darkroom_preset_smoke();export_current_color_without_preview();return 0;}
