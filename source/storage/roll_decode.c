#include "roll.h"
#include "film_runtime_contract.h"
#include "storage_internal.h"
#include <float.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* Local, versioned, IEEE float32 little-endian scene cache. No recipe,
 * grading, clipping or display transfer is baked into the cached pixels. */
enum {CACHE_HEADER=64, CACHE_BLOCK=4092};
static const char *last_stage="not started";
static char last_stage_detail[64];
static int last_errno;
const char *film_roll_decode_last_stage(void){return last_stage;}
int film_roll_decode_last_errno(void){return last_errno;}

_Static_assert(sizeof(float)==4&&FLT_RADIX==2&&FLT_MANT_DIG==24,"scene cache requires binary32");
static uint32_t crc(uint32_t c,const uint8_t *p,size_t n)
{
    static const uint32_t nibble[16]={
        0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c
    };
    for(size_t i=0;i<n;++i){
        c^=p[i];c=(c>>4)^nibble[c&15];c=(c>>4)^nibble[c&15];
    }
    return c;
}
static void put(uint8_t *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(uint8_t)(v>>(8*i));}
static uint32_t get(const uint8_t *p)
{return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void put64(uint8_t *p,uint64_t v){put(p,(uint32_t)v);put(p+4,(uint32_t)(v>>32));}
static uint64_t get64(const uint8_t *p){return get(p)|(uint64_t)get(p+4)<<32;}
static FilmStatus cache_path(char *name,size_t size,const char *directory,unsigned id)
{
    if(!directory||!*directory||!id||id>9999)return FILM_INVALID;
    size_t n=strlen(directory);while(n&&directory[n-1]=='/')--n;
    if(n>400)return FILM_INVALID;
    int length=snprintf(name,size,"%.*s/ROLL%04u.F3C",(int)n,directory,id);
    return length>=0&&(size_t)length<size?FILM_OK:FILM_INVALID;
}
static bool same_original(const struct stat *a,const struct stat *b)
{
    if(a->st_size!=b->st_size || a->st_mtime!=b->st_mtime ||
       a->st_dev!=b->st_dev || a->st_ino!=b->st_ino)return false;
#ifdef __APPLE__
    return a->st_mtimespec.tv_nsec==b->st_mtimespec.tv_nsec &&
           a->st_ctimespec.tv_sec==b->st_ctimespec.tv_sec && a->st_ctimespec.tv_nsec==b->st_ctimespec.tv_nsec;
#elif !defined(__3DS__)
    return a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
#else
    return true; /* FAT stat granularity is not sufficient to bind a cache to bytes. */
#endif
}

static FilmStatus open_original(const char *directory,unsigned id,struct stat *st,char name[512],FILE **out)
{
    FilmStatus s=film_roll_original_path(name,512,directory,id);
    if(s!=FILM_OK)return s;
    struct stat path;
    if(stat(name,&path)||!S_ISREG(path.st_mode))return FILM_IO;
    FILE *f=fopen(name,"rb");
    if(!f)return FILM_IO;
    if(fstat(fileno(f),st)||!same_original(&path,st)){
        fclose(f);return FILM_IO;
    }
    *out=f;
    return FILM_OK;
}

static FilmStatus recheck_original(FILE *file,const char *path,const struct stat *before)
{
    struct stat current,entry;
    if(fstat(fileno(file),&current)||stat(path,&entry))return FILM_IO;
    if(!same_original(before,&current)||!same_original(&current,&entry))return FILM_CORRUPT;
    return FILM_OK;
}

static FilmStatus original_bytes_crc(FILE *file,const struct stat *st,uint32_t *out)
{
    /* An extra sequential read, not a decode or a second full-size buffer. */
    if(st->st_size<=0||st->st_size>FILM_NATIVE_MEDIA_MAX_BYTES)return FILM_CORRUPT;
    if(fseek(file,0,SEEK_SET))return FILM_IO;
    uint8_t bytes[CACHE_BLOCK];
    uint32_t sum=UINT32_MAX;
    for(size_t left=(size_t)st->st_size;left;){
        size_t n=left>sizeof bytes?sizeof bytes:left;
        if(fread(bytes,1,n,file)!=n)return ferror(file)?FILM_IO:FILM_CORRUPT;
        sum=crc(sum,bytes,n);
        left-=n;
    }
    if(fgetc(file)!=EOF)return FILM_CORRUPT;
    if(ferror(file))return FILM_IO;
    *out=~sum;
    return FILM_OK;
}

static FilmStatus write_cache(const FilmRawScene *scene,
    const struct stat *original,const char *directory,unsigned id,uint32_t source_crc,uint32_t bytes_crc,FilmRollWriteDetail *detail)
{
    char name[512];FilmStatus s=cache_path(name,sizeof name,directory,id);
    if(s!=FILM_OK)return s;
    FilmWrite write;s=film_write_begin_roll(&write,name,detail);if(s!=FILM_OK)return s;
    uint8_t header[CACHE_HEADER]={'F','3','S','C'},block[CACHE_BLOCK];
    put(header+4,FILM_RAW_SCENE_CACHE_VERSION);put(header+8,id);put(header+12,scene->width);put(header+16,scene->height);
    put(header+20,source_crc);put(header+44,bytes_crc);
    put64(header+24,(uint64_t)original->st_size);put64(header+32,(uint64_t)original->st_mtime);
    errno=0;
    if(fwrite(header,1,sizeof header,write.file)!=sizeof header)s=FILM_IO;
    uint32_t sum=UINT32_MAX;size_t count=(size_t)scene->width*scene->height;
    for(size_t first=0;s==FILM_OK&&first<count;){
        size_t n=count-first;if(n>CACHE_BLOCK/12)n=CACHE_BLOCK/12;
        for(size_t i=0;i<n;++i){
            FilmRgb a=scene->pixels[first+i];float values[3]={a.r,a.g,a.b};
            for(unsigned c=0;c<3;++c){uint32_t bits;memcpy(&bits,values+c,4);put(block+i*12+c*4,bits);}
        }
        sum=crc(sum,block,n*12);
        if(fwrite(block,12,n,write.file)!=n)s=FILM_IO;
        first+=n;
    }
    put(header+40,~sum);put(header+60,~crc(UINT32_MAX,header,60));
    if(s==FILM_OK&&(fseek(write.file,0,SEEK_SET)||fwrite(header,1,sizeof header,write.file)!=sizeof header))s=FILM_IO;
    return film_write_end_roll(&write,s,detail);
}

FilmStatus film_roll_decode(const char *originals,const char *previews,unsigned id,FilmRawScene *out,FilmRecipe *recipe)
{
    if((out&&out->pixels)||(recipe&&!out))return FILM_INVALID;
    last_stage="DNG original path";last_errno=0;
    char name[512];struct stat before;FILE *original=NULL;
    FilmStatus s=open_original(originals,id,&before,name,&original);
    FilmFrame frame={0};FilmRawScene scene={0};
    FilmRollWriteDetail detail={0};
    if(s==FILM_OK){last_stage="DNG read / digest";s=film_frame_read_stream(original,&frame);}
    if(s==FILM_OK&&frame.source.format==FILM_RAW10_RGGB){
        const uint32_t source_crc=film_roll_frame_crc(&frame);
        last_stage="RAW linear scene decode";
        s=film_raw_frame_scene(&frame,NULL,&scene);
        uint32_t bytes_crc=0;
        if(s==FILM_OK){last_stage="DNG content digest";s=original_bytes_crc(original,&before,&bytes_crc);}
        if(s==FILM_OK){last_stage="DNG recheck";s=recheck_original(original,name,&before);}
        if(s==FILM_OK){last_stage="F3C scene cache";s=write_cache(&scene,&before,previews,id,source_crc,bytes_crc,&detail);}
        if(s==FILM_OK){
            last_stage="JPG/F3I preview publish";
            s=film_roll_pair_publish_with_crc(&frame,&scene,previews,id,&source_crc,&detail);
            if(s!=FILM_OK)last_stage=film_roll_pair_publish_last_stage();
        }
    }else if(s==FILM_OK){
        /* Legacy native originals retain their established decode path. */
        last_stage="JPG/F3I legacy publish";
        s=film_roll_pair_publish_with_crc(&frame,NULL,previews,id,NULL,&detail);
        if(s!=FILM_OK)last_stage=film_roll_pair_publish_last_stage();
    }
    if(original)fclose(original);
    if(s==FILM_OK&&out){*out=scene;scene=(FilmRawScene){0};if(recipe)*recipe=frame.recipe;}
    if(s!=FILM_OK){
        last_errno=detail.step?detail.system_error:errno;
        if(detail.step){
            snprintf(last_stage_detail,sizeof last_stage_detail,"%s %s",last_stage,detail.step);
            last_stage=last_stage_detail;
        }
    }
    else{last_stage="complete";last_errno=0;}
    film_raw_scene_free(&scene);film_frame_free(&frame);return s;
}

FilmStatus film_roll_decode_load(const char *originals,const char *previews,unsigned id,FilmRawScene *out)
{
    if(!out||out->pixels)return FILM_INVALID;
    char name[512],source_path[512];struct stat st;FilmRollPair pair={0};FILE *original=NULL;
    FilmStatus s=film_roll_pair_index(previews,id,&pair);
    if(s!=FILM_OK)return s;
    if(pair.format!=FILM_RAW10_RGGB)return FILM_UNSUPPORTED;
    s=cache_path(name,sizeof name,previews,id);if(s!=FILM_OK)return s;
    FILE *f=fopen(name,"rb");if(!f)return FILM_IO;
    s=open_original(originals,id,&st,source_path,&original);
    uint8_t header[CACHE_HEADER],block[CACHE_BLOCK];
    if(s==FILM_OK&&fread(header,1,sizeof header,f)!=sizeof header)s=FILM_CORRUPT;
    if(s==FILM_OK&&(memcmp(header,"F3SC",4)||get(header+4)!=FILM_RAW_SCENE_CACHE_VERSION||get(header+8)!=id||
       get(header+12)!=pair.width||get(header+16)!=pair.height||get(header+20)!=pair.source_crc||
       get64(header+24)!=(uint64_t)st.st_size||get64(header+32)!=(uint64_t)st.st_mtime||
       get(header+60)!=~crc(UINT32_MAX,header,60)))s=FILM_CORRUPT;
    uint32_t bytes_crc=0;
    if(s==FILM_OK)s=original_bytes_crc(original,&st,&bytes_crc);
    if(s==FILM_OK&&bytes_crc!=get(header+44))s=FILM_CORRUPT;
    size_t count=(size_t)pair.width*pair.height;FilmRgb *pixels=NULL;
    if(s==FILM_OK){pixels=malloc(count*sizeof *pixels);if(!pixels)s=FILM_NOMEM;}
    uint32_t sum=UINT32_MAX;
    for(size_t first=0;s==FILM_OK&&first<count;){
        size_t n=count-first;if(n>CACHE_BLOCK/12)n=CACHE_BLOCK/12;
        if(fread(block,12,n,f)!=n){s=FILM_CORRUPT;break;}
        sum=crc(sum,block,n*12);
        for(size_t i=0;i<n;++i){float values[3];
            for(unsigned c=0;c<3;++c){uint32_t bits=get(block+i*12+c*4);memcpy(values+c,&bits,4);if(!isfinite(values[c]))s=FILM_CORRUPT;}
            pixels[first+i]=(FilmRgb){values[0],values[1],values[2]};
        }
        first+=n;
    }
    if(s==FILM_OK&&(get(header+40)!=~sum||fgetc(f)!=EOF||ferror(f)))s=FILM_CORRUPT;
    if(fclose(f)&&s==FILM_OK)s=FILM_IO;
    if(s==FILM_OK)s=recheck_original(original,source_path,&st);
    if(original&&fclose(original)&&s==FILM_OK)s=FILM_IO;
    if(s==FILM_OK)*out=(FilmRawScene){pair.width,pair.height,pixels};else free(pixels);
    return s;
}

void film_roll_scene_discard(FilmRollScene *cache)
{
    film_raw_scene_free(&cache->scene);
    cache->id = 0;
    cache->calibration = 0;
    cache->originals[0]=cache->previews[0]=0;
}

static bool valid_namespaces(const char *originals,const char *previews)
{
    return originals&&*originals&&previews&&*previews&&strlen(originals)<512&&strlen(previews)<512;
}

static void bind_scene(FilmRollScene *cache,const char *originals,const char *previews,unsigned id)
{
    strcpy(cache->originals,originals);
    strcpy(cache->previews,previews);
    cache->id=id;
}

FilmStatus film_roll_scene_decode(const char *originals,const char *previews,unsigned id,FilmRollScene *cache)
{
    if(!cache||!valid_namespaces(originals,previews))return FILM_INVALID;
    film_roll_scene_discard(cache);
    FilmStatus s=film_roll_decode(originals,previews,id,&cache->scene,&cache->recipe);
    if(s==FILM_OK&&cache->scene.pixels)bind_scene(cache,originals,previews,id);
    return s;
}

FilmStatus film_roll_scene_load(const char *originals, const char *previews, unsigned id,
                                FilmRollScene *cache, FilmPixelFormat *format, FilmFrame *frame)
{
    if (!cache || !format || !frame || !id) return FILM_INVALID;
    *format = 0;
    if (!valid_namespaces(originals,previews)) {
        film_roll_scene_discard(cache);
        return FILM_INVALID;
    }
    if (cache->id == id && cache->scene.pixels && !strcmp(cache->originals,originals) &&
        !strcmp(cache->previews,previews)) {
        *format = FILM_RAW10_RGGB;
        frame->recipe = cache->recipe;
        frame->source.width = cache->scene.width;
        frame->source.height = cache->scene.height;
        return FILM_OK;
    }

    film_roll_scene_discard(cache);
    FilmRollPair pair = {0};
    FilmStatus status = film_roll_pair_index(previews, id, &pair);
    if (status != FILM_OK) return status;
    bool raw = pair.format == FILM_RAW10_RGGB;
    if (raw) {
        status = film_roll_decode_load(originals, previews, id, &cache->scene);
        if (status != FILM_OK) return status;
    }

    char path[512];
    status = film_roll_original_path(path, sizeof path, originals, id);
    /* Standard DNG uses the default recipe. Legacy F3S embeds its own. */
    if (status == FILM_OK && (!raw || !strcasecmp(path + strlen(path) - 4, ".F3S")))
        status = film_roll_read_paired_frame(path, &pair, frame);
    if (status != FILM_OK) {
        film_roll_scene_discard(cache);
        return status;
    }
    if (raw) {
        bind_scene(cache,originals,previews,id);
        cache->recipe = frame->recipe;
        frame->source.width = pair.width;
        frame->source.height = pair.height;
    }
    *format = pair.format;
    return FILM_OK;
}
