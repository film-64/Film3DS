#include "roll.h"
#include "native_decode.h"
#include "film_runtime_contract.h"
#include "storage_internal.h"
#include <errno.h>
#include <stdlib.h>
#include <math.h>
#include <strings.h>
#include <sys/stat.h>
#include <string.h>

enum {INDEX_BYTES=44,JPEG_LIMIT=256*1024};
static const char *publish_stage="not started";
const char *film_roll_pair_publish_last_stage(void){return publish_stage;}
static uint32_t update(uint32_t crc,const uint8_t *data,size_t n)
{for(size_t i=0;i<n;++i){crc^=data[i];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?UINT32_C(0xedb88320):0);}return crc;}
static void put(uint8_t *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(uint8_t)(v>>(8*i));}
static uint32_t get(const uint8_t *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static FilmStatus path(char *out,size_t capacity,const char *directory,unsigned id,const char *extension)
{
    if(!directory||!*directory||!id||id>9999)return FILM_INVALID;
    size_t n=strlen(directory);while(n&&directory[n-1]=='/')--n;if(n>400)return FILM_INVALID;
    int written=snprintf(out,capacity,"%.*s/ROLL%04u.%s",(int)n,directory,id,extension);
    return written>=0&&(size_t)written<capacity?FILM_OK:FILM_INVALID;
}
static bool shape(unsigned w,unsigned h,FilmPixelFormat format)
{return w&&h&&(size_t)w<=FILM_RAW_MAX_PIXELS/h&&film_image_bytes(w,h,format);}
uint32_t film_roll_source_crc(const FilmImage *image)
{
    uint8_t dimensions[12];put(dimensions,image->width);put(dimensions+4,image->height);put(dimensions+8,image->format);
    return ~update(update(UINT32_MAX,dimensions,sizeof dimensions),image->pixels,film_image_bytes(image->width,image->height,image->format));
}
uint32_t film_roll_frame_crc(const FilmFrame *frame)
{
    uint32_t crc=film_roll_source_crc(&frame->source);
    if(frame->source.format!=FILM_RAW10_RGGB)return crc;
    unsigned white=frame->raw_white?frame->raw_white:1023;
    uint8_t levels[20];
    bool legacy=white==1023;
    for(unsigned i=0;i<4;i++){
        legacy=legacy&&frame->raw_black[i]==0;
        put(levels+4*i,frame->raw_black[i]);
    }
    put(levels+16,white);
    return legacy?crc:~update(~crc,levels,sizeof levels);
}
static FilmStatus encoded(const char *name,uint8_t **data,size_t *bytes)
{
    FILE *f=fopen(name,"rb");if(!f)return FILM_IO;
    uint8_t *p=malloc(JPEG_LIMIT);if(!p){fclose(f);return FILM_NOMEM;}
    size_t n=fread(p,1,JPEG_LIMIT,f);bool ok=!ferror(f)&&fgetc(f)==EOF;if(fclose(f))ok=false;
    if(!ok){free(p);return FILM_CORRUPT;}*data=p;*bytes=n;return FILM_OK;
}
FilmStatus film_roll_pair_index(const char *source,const char *directory,unsigned id,FilmRollPair *out)
{
    if(!film_runtime_source_is(source,"film-roll-pair-index/v1"))return FILM_STATE;
    char name[512];if(!out||path(name,sizeof name,directory,id,"F3I")!=FILM_OK)return FILM_INVALID;
    FILE *f=fopen(name,"rb");if(!f)return FILM_IO;uint8_t b[INDEX_BYTES];
    bool ok=fread(b,1,sizeof b,f)==sizeof b&&fgetc(f)==EOF&&!ferror(f);if(fclose(f))ok=false;
    if(!ok||memcmp(b,"F3RI",4)||get(b+4)!=1||get(b+8)!=id||get(b+32)!=320||get(b+36)!=240||get(b+40)!=~update(UINT32_MAX,b,40))return FILM_CORRUPT;
    FilmRollPair pair={.id=id,.format=(FilmPixelFormat)get(b+12),.width=get(b+16),.height=get(b+20),.source_crc=get(b+24),.jpeg_crc=get(b+28)};
    if(!shape(pair.width,pair.height,pair.format))return FILM_CORRUPT;
    *out=pair;return FILM_OK;
}
FilmStatus film_roll_jpeg_preview(const char *source,const char *directory,unsigned id,FilmRollPair *pair_out,FilmImage *out)
{
    if(!film_runtime_source_is(source,"film-roll-jpeg-preview/v1"))return FILM_STATE;
    if(!out||out->pixels)return FILM_INVALID;
    FilmRollPair pair={0};FilmStatus s=film_roll_pair_index("film-roll-pair-index/v1",directory,id,&pair);
    if(s!=FILM_OK)return s;
    char name[512];s=path(name,sizeof name,directory,id,"JPG");uint8_t *data=NULL;size_t bytes=0;
    if(s==FILM_OK)s=encoded(name,&data,&bytes);
    if(s==FILM_OK&&pair.jpeg_crc!=~update(UINT32_MAX,data,bytes))s=FILM_CORRUPT;
    FilmNativeMedia media={0};
    if(s==FILM_OK)s=film_native_media_inspect("film-native-media-inspect/v1",data,bytes,&media);
    if(s==FILM_OK&&(media.count!=1||media.images[0].width!=320||media.images[0].height!=240))s=FILM_CORRUPT;
    if(s==FILM_OK)s=film_image_alloc(out,320,240,FILM_RGB24);
    unsigned w=0,h=0;
    if(s==FILM_OK)s=film_native_jpeg_decode("film-native-jpeg-decode/v1",data,bytes,0,out->pixels,960,320*240*3,&w,&h);
    free(data);
    if(s==FILM_OK){if(pair_out)*pair_out=pair;}else film_image_free(out);
    return s;
}

static FilmStatus open_roll_export(const char *path, FilmImage *out, bool thumbnail)
{
    if (!film_runtime_source_valid("film-roll-export-preview/v1")) return FILM_STATE;
    if (!path || !out || out->pixels) return FILM_INVALID;
    struct stat info;
    if (stat(path, &info) != 0) return FILM_IO;
    if (!S_ISREG(info.st_mode) || info.st_size <= 0 || info.st_size > FILM_NATIVE_MEDIA_MAX_BYTES)
        return FILM_UNSUPPORTED;
    size_t bytes = (size_t)info.st_size;
    FILE *file = fopen(path, "rb");
    if (!file) return FILM_IO;
    uint8_t *data = malloc(bytes);
    FilmStatus status = FILM_NOMEM;
    if (data)
        status = fread(data, 1, bytes, file) == bytes && fgetc(file) == EOF && !ferror(file) ? FILM_OK : FILM_IO;
    if (fclose(file) && status == FILM_OK) status = FILM_IO;
    if (status == FILM_OK) status = thumbnail ? film_native_jpeg_decode_thumbnail(data, bytes, out) :
                                               film_native_jpeg_decode_preview(data, bytes, out);
    free(data);
    return status;
}

FilmStatus film_roll_export_preview(const char *path, FilmImage *out)
{
    return open_roll_export(path, out, false);
}

FilmStatus film_roll_export_thumbnail(const char *path, FilmImage *out)
{
    return open_roll_export(path, out, true);
}
FilmStatus film_roll_pair_publish_with_crc(const char *source,const FilmFrame *frame,const FilmRawScene *scene,
    const char *directory,unsigned id,const uint32_t *known_crc,FilmRollWriteDetail *detail)
{
    if (!film_runtime_source_is(source, "film-roll-pair-publish/v1") &&
        !film_runtime_source_is(source, "film-roll-decode/v1")) return FILM_STATE;
    if(!frame||!frame->source.pixels||!shape(frame->source.width,frame->source.height,frame->source.format))return FILM_INVALID;
    if(scene&&(!scene->pixels||frame->source.format!=FILM_RAW10_RGGB||scene->width!=frame->source.width||scene->height!=frame->source.height))return FILM_INVALID;
    uint32_t source_crc = known_crc ? *known_crc : film_roll_frame_crc(frame);
    publish_stage="JPG path";
    char jpeg[512],index[512];FilmStatus s=path(jpeg,sizeof jpeg,directory,id,"JPG");
    if(s==FILM_OK)s=path(index,sizeof index,directory,id,"F3I");
    if(s!=FILM_OK)return s;
    FilmRawScene decoded={0};
    if(frame->source.format==FILM_RAW10_RGGB&&!scene){s=film_raw_frame_scene(frame,NULL,&decoded);scene=&decoded;}
    FilmImage small={0};
    if(s==FILM_OK){publish_stage="JPG RGB allocation";s=film_image_alloc(&small,320,240,FILM_RGB24);}
    for(unsigned y=0;s==FILM_OK&&y<240;++y)for(unsigned x=0;x<320;++x){
        unsigned sx=x*frame->source.width/320,sy=y*frame->source.height/240;
        FilmRgb rgb=scene?scene->pixels[(size_t)sy*scene->width+sx]:film_decode_pixel(&frame->source,sx,sy,frame->recipe.yuv);
        float values[3]={rgb.r,rgb.g,rgb.b};
        for(unsigned c=0;c<3;++c){
            float v=values[c];if(!isfinite(v)){s=FILM_CORRUPT;break;}
            if(scene){v=fmaxf(v,0);v=v<=.0031308f?12.92f*v:1.055f*powf(v,1/2.4f)-.055f;}
            small.pixels[((size_t)y*320+x)*3+c]=(uint8_t)lroundf(fminf(fmaxf(v,0),1)*255);
        }
    }
    film_raw_scene_free(&decoded);
    if(s==FILM_OK){publish_stage="JPG encode/write";s=film_jpeg_write_roll(jpeg,&small,70,detail);}
    film_image_free(&small);if(s!=FILM_OK)return s;
    publish_stage="JPG readback";uint8_t *data=NULL;size_t bytes=0;
    s=encoded(jpeg,&data,&bytes);if(s!=FILM_OK)return s;
    uint32_t jpeg_crc=~update(UINT32_MAX,data,bytes);free(data);
    uint8_t b[INDEX_BYTES]={'F','3','R','I'};put(b+4,1);put(b+8,id);put(b+12,frame->source.format);
    put(b+16,frame->source.width);put(b+20,frame->source.height);put(b+24,source_crc);
    put(b+28,jpeg_crc);put(b+32,320);put(b+36,240);put(b+40,~update(UINT32_MAX,b,40));
    publish_stage="F3I index write";
    FilmWrite write;s=film_write_begin_roll(&write,index,detail);if(s!=FILM_OK)return s;
    errno=0;
    if(fwrite(b,1,sizeof b,write.file)!=sizeof b)s=FILM_IO;
    s=film_write_end_roll(&write,s,detail);
    if(s==FILM_OK)publish_stage="complete";
    return s;
}
FilmStatus film_roll_pair_publish(const char *source,const FilmFrame *frame,const FilmRawScene *scene,const char *directory,unsigned id)
{
    return film_roll_pair_publish_with_crc(source,frame,scene,directory,id,NULL,NULL);
}
FilmStatus film_roll_pair_verify(const char *source,const FilmFrame *frame,const FilmRollPair *pair)
{
    if(!film_runtime_source_is(source,"film-roll-original-open/v1"))return FILM_STATE;
    if(!frame||!pair||!frame->source.pixels||!shape(frame->source.width,frame->source.height,frame->source.format))return FILM_INVALID;
    return pair->format==frame->source.format&&pair->width==frame->source.width&&pair->height==frame->source.height&&
        pair->source_crc==film_roll_frame_crc(frame)?FILM_OK:FILM_CORRUPT;
}

FilmStatus film_roll_prepare_catalog(const char *source,const char *originals,const char *previews,const uint16_t *ids,unsigned count,
    bool (*notify)(unsigned,unsigned,unsigned))
{
    if(!film_runtime_source_is(source,"film-preview-catalog-prepare/v1"))return FILM_STATE;
    if(!originals||!previews||(!ids&&count)||count>9999)return FILM_INVALID;
    for(unsigned i=0;i<count;++i){
        if(!ids[i]||ids[i]>9999||(i&&ids[i]<=ids[i-1]))return FILM_INVALID;
    }
    for(unsigned i=0;i<count;++i){
        if(notify&&!notify(i+1,count,ids[i]))return FILM_STATE;
        FilmFrame frame={0};char name[512];
        FilmStatus status=film_roll_original_path(name,sizeof name,originals,ids[i]);
        if(status==FILM_OK)status=film_frame_read(name,&frame);
        if(status!=FILM_OK){film_frame_free(&frame);return status;}
        FilmRollPair pair={0};FilmImage image={0};
        status=film_roll_jpeg_preview("film-roll-jpeg-preview/v1",previews,ids[i],&pair,&image);
        film_image_free(&image);
        if(status==FILM_OK)status=film_roll_pair_verify("film-roll-original-open/v1",&frame,&pair);
        /* Only missing/corrupt derived data is repairable; allocation and
         * other errors are surfaced without a second compute attempt. */
        if(status==FILM_CORRUPT||status==FILM_IO)
            status=film_roll_pair_publish("film-roll-pair-publish/v1",&frame,NULL,previews,ids[i]);
        film_frame_free(&frame);if(status!=FILM_OK)return status;
    }
    return FILM_OK;
}

FilmStatus film_roll_capture_save_timed(const char *source,const FilmFrame *frame,
    const char *original,const char *previews,unsigned id,FilmRollSaveResult *result,
    uint64_t (*clock)(void))
{
    if(!result)return FILM_INVALID;
    *result=(FilmRollSaveResult){.write_status=FILM_STATE,.verification_status=FILM_STATE,.preview_status=FILM_STATE};
    if(!film_runtime_source_is(source,"film-roll-capture-save/v1"))return FILM_STATE;
    if(!frame||!original||!previews||!id||id>9999)return FILM_INVALID;
    if(frame->source.format!=FILM_RAW10_RGGB)return result->write_status=FILM_UNSUPPORTED;
    size_t length=strlen(original);
    if(length<4||strcasecmp(original+length-4,".DNG"))return result->write_status=FILM_INVALID;
    struct stat existing;
    if(!stat(original,&existing))return result->write_status=FILM_STATE;
    if(errno!=ENOENT)return result->write_status=FILM_IO;
    result->write_status=film_dng_write_new(original, frame);
    if (clock) result->write_finished_tick = clock();
    result->written=result->write_status==FILM_OK;
    if(!result->written)return result->write_status;
    result->verification_status = film_dng_verify_original(original, frame);
    if (clock) result->verify_finished_tick = clock();
    if(result->verification_status!=FILM_OK)return result->verification_status;
    /* Deliberately deferred: Roll shows a placeholder until explicit decode. */
    return FILM_OK; /* Commit/verification success is independent of preview. */
}


FilmStatus film_roll_capture_save(const char *source, const FilmFrame *frame, const char *original,
    const char *previews, unsigned id, FilmRollSaveResult *result)
{
    return film_roll_capture_save_timed(source, frame, original, previews, id, result, NULL);
}

FilmStatus film_roll_read_paired_frame(const char *path, const FilmRollPair *pair, FilmFrame *frame)
{
    FilmStatus status = film_frame_read(path, frame);
    if (status == FILM_OK) status = film_roll_pair_verify("film-roll-original-open/v1", frame, pair);
    if (status != FILM_OK) film_frame_free(frame);
    return status;
}

FilmStatus film_roll_open_original(const char *directory, const char *previews, unsigned id,
                                  FilmFrame *frame, FilmRollPair *pair)
{
    FilmStatus status = film_roll_pair_index("film-roll-pair-index/v1", previews, id, pair);
    char path[512];
    if (status == FILM_OK) status = film_roll_original_path(path, sizeof path, directory, id);
    return status == FILM_OK ? film_roll_read_paired_frame(path, pair, frame) : status;
}
