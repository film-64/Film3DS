#include "storage_internal.h"
#include "../color/lut_bake_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(float)==4 && FLT_RADIX==2 && FLT_MANT_DIG==24 && FLT_MAX_EXP==128,
    "F3LB requires four-byte IEEE-754 binary32");
enum { HEADER = 64, FORMAT = 1, ALGORITHM = 1 };

static void put32(uint8_t *out,uint32_t value)
{
    for(unsigned i=0;i<4;++i)out[i]=(uint8_t)(value>>(8*i));
}

static uint32_t get32(const uint8_t *in)
{
    return (uint32_t)in[0]|(uint32_t)in[1]<<8|(uint32_t)in[2]<<16|(uint32_t)in[3]<<24;
}

static void putfloat(uint8_t *out,float value)
{
    uint32_t bits;
    memcpy(&bits,&value,4);
    put32(out,bits);
}

static float getfloat(const uint8_t *in)
{
    float value;
    uint32_t bits=get32(in);
    memcpy(&value,&bits,4);
    return value;
}

static uint32_t update(uint32_t crc,const uint8_t *data,size_t length)
{
    for(size_t i=0;i<length;++i){
        crc^=data[i];
        for(unsigned k=0;k<8;++k)crc=(crc>>1)^(0xedb88320u & (0u-(crc&1u)));
    }
    return crc;
}

static void key(uint8_t out[HEADER],const FilmLut *lut,const FilmProfile *profile)
{
    memcpy(out,"F3LB",4);
    put32(out+4,FORMAT);
    put32(out+8,ALGORITHM);
    put32(out+12,lut->source_crc32);
    put32(out+16,(uint32_t)lut->source_bytes);
    put32(out+20,(uint32_t)(lut->source_bytes>>32));
    put32(out+24,lut->size);
    putfloat(out+28,profile->strength);
    const float domain[]={lut->min.r,lut->min.g,lut->min.b,lut->max.r,lut->max.g,lut->max.b};
    for(unsigned i=0;i<6;++i)putfloat(out+32+i*4,domain[i]);
    out[56]=(uint8_t)profile->input; out[57]=(uint8_t)profile->output;
    out[58]=(uint8_t)lut->input; out[59]=(uint8_t)lut->output;
    out[60]=(uint8_t)(lut->trilinear|(lut->shadow_shaper<<1)|(lut->has_transfer<<2)|
        (lut->vendor_transfer<<3)|(lut->has_adapter<<4)|(lut->bypass_raw_shoulder<<5)|
        (lut->has_output_intent<<6)|(lut->scene_output<<7));
    out[61]=lut->map_output_peak;
    out[62]=0;out[63]=0;
}

static bool read_cache(const char *path,const uint8_t header[HEADER],size_t count,FilmLut *lut,
                       float strength,bool *absent)
{
#ifdef __3DS__
    /* The device caller uses SD FAT, without links or special file nodes.
     * Do not depend on POSIX-only open flags in libctru. */
    int fd=open(path,O_RDONLY);
#else
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
#endif
    if(fd<0){*absent=errno==ENOENT;return false;}
    struct stat st;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size!=(off_t)(HEADER+count*12+4)){
        close(fd);return false;
    }
    FILE *f=fdopen(fd,"rb");
    if(!f){close(fd);return false;}
    uint8_t received[HEADER], bytes[12];
    FilmRgb *samples=NULL;
    bool ok=fread(received,1,HEADER,f)==HEADER && !memcmp(received,header,HEADER);
    if(ok){samples=malloc(count*sizeof *samples);ok=samples!=NULL;}
    uint32_t crc=update(UINT32_MAX,header,HEADER);
    for(size_t i=0;ok&&i<count;++i){
        ok=fread(bytes,1,12,f)==12;
        if(!ok)break;
        crc=update(crc,bytes,12);
        FilmRgb rgb={getfloat(bytes),getfloat(bytes+4),getfloat(bytes+8)};
        /* Leave one part in 2^18 for the two rounded products and sum. */
        const float limit=FILM_LUT_BAKE_LIMIT+0x1p-18f;
        ok=fabsf(rgb.r)<=limit && fabsf(rgb.g)<=limit && fabsf(rgb.b)<=limit;
        samples[i]=rgb;
    }
    ok=ok && fread(bytes,1,4,f)==4 && get32(bytes)==~crc && fgetc(f)==EOF && !ferror(f);
    if(fclose(f))ok=false;
    if(!ok){free(samples);return false;}
    free(lut->blend_samples);
    lut->blend_samples=samples;
    lut->blend_strength=strength;
    return true;
}

static void publish(const char *path,const uint8_t header[HEADER],size_t count,const FilmRgb *samples)
{
    FilmWrite w;
    if(film_write_begin(&w,path)!=FILM_OK)return;
    bool ok=fwrite(header,1,HEADER,w.file)==HEADER;
    uint32_t crc=update(UINT32_MAX,header,HEADER);
    uint8_t bytes[12];
    for(size_t i=0;ok&&i<count;++i){
        putfloat(bytes,samples[i].r);putfloat(bytes+4,samples[i].g);putfloat(bytes+8,samples[i].b);
        crc=update(crc,bytes,12);
        ok=fwrite(bytes,1,12,w.file)==12;
    }
    put32(bytes,~crc);
    ok=ok && fwrite(bytes,1,4,w.file)==4;
    /* Never replace a previous entry, including a malformed or foreign file. */
    film_write_end_new(&w,ok?FILM_OK:FILM_IO);
}

FilmStatus film_lut_cache_blend(FilmLut *lut,const FilmProfile *profile,const char *directory,bool *hit)
{
    if(hit)*hit=false;
    size_t count=film_lut_blend_count(lut,profile);
    /* In-memory custom LUTs have no exact parsed-byte identity. */
    if(!count||!directory||!lut->source_bytes)return film_lut_bake_blend(lut,profile);
    struct stat st;
    if(stat(directory,&st)||!S_ISDIR(st.st_mode))return film_lut_bake_blend(lut,profile);
    uint8_t header[HEADER];
    key(header,lut,profile);
    char path[4096];
    int len=snprintf(path,sizeof path,"%s/F3LB-%08" PRIx32 "-%08" PRIx32 ".F3LB",directory,
                     lut->source_crc32,~update(UINT32_MAX,header,HEADER));
    if(len<0||(size_t)len>=sizeof path)return film_lut_bake_blend(lut,profile);
    bool absent=false;
    if(read_cache(path,header,count,lut,profile->strength,&absent)){
        if(hit)*hit=true;
        return FILM_OK;
    }
    FilmStatus result=film_lut_bake_blend(lut,profile);
    if(result==FILM_OK&&absent)publish(path,header,count,lut->blend_samples);
    return result;
}
