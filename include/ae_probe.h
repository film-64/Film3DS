#ifndef FILM_AE_PROBE_H
#define FILM_AE_PROBE_H
#include "platform_camera.h"
#include <stdint.h>
#include <stdbool.h>

// Match hardware_seed: the sensor must be idle before any per-frame IPC or SD work.
static inline FilmStatus ae_receive_one(FilmCamera *cam,FilmFrame *frame,FilmCaptureTiming *timing)
{
    if(cam->streaming || cam->preview_event || !cam->dma_safe)return FILM_STATE;
    FilmStatus status=film_camera_measure(cam,frame,FILM_AE_KEEP_STREAM,timing);
    if(status!=FILM_OK)return status;
    return cam->dma_safe && !cam->streaming && !cam->preview_event ? FILM_OK : FILM_STATE;
}

typedef struct { uint16_t address, before, target; } AeChange;
typedef struct { AeChange items[6]; unsigned count, dirty; } AePlan;

static inline bool ae_plan(AePlan *p, char group, unsigned id, unsigned seq,
                           const uint16_t native[6], const uint16_t current[3])
{
    *p = (AePlan){0};
    if (seq > 255 || !(seq & 1)) return false;
    if (group == 'B' && id < sizeof film_ae_masks) {
        if (film_ae_masks[id])
            p->items[p->count++] = (AeChange){0xa102,seq,seq & ~film_ae_masks[id]};
        return true;
    }
    if (group != 'C' || id > 7) return false;
    // C7 repeats C4 and measures release. Only narrow the live native envelope.
    const unsigned bits[] = {0,2,3,12,15,31,32,15};
    for (unsigned i=0; i<6; ++i) {
        if (!(bits[id] & (1u<<i))) continue;
        unsigned value;
        if (i<4) {
            value=current[i/2];
            if (native[i|1]>255 || value<native[i&~1u] || value>native[i|1]) return false;
        } else if (i==4) {
            value=current[2];
            if (value<128 || value>512 || value>native[i]) return false;
        } else {
            if (native[i]>=255) return false;
            value=native[i]+1;
        }
        p->items[p->count++]=(AeChange){film_ae_limits[i],native[i],value};
    }
    return true;
}

typedef bool (*AeSet)(void *,uint16_t,uint16_t);
static inline bool ae_apply(AePlan *p, AeSet set, void *ctx)
{
    while (p->dirty<p->count) {
        // A failed acknowledgement can still mean the write reached the chip.
        AeChange c=p->items[p->dirty++];
        if (!set(ctx,c.address,c.target)) return false;
    }
    return true;
}
static inline bool ae_undo(AePlan *p, AeSet set, void *ctx)
{
    bool ok=true;
    while (p->dirty) {
        AeChange c=p->items[--p->dirty];
        if (!set(ctx,c.address,c.before)) ok=false;
    }
    return ok;
}
typedef struct {
    unsigned y,base,low,streak;
    bool dark,clear;
} AeLight;

static inline void ae_light_sample(AeLight *l,unsigned frame,unsigned y)
{
    l->y=y;
    if(frame<=AE_OPEN_END){
        l->base=y;
        l->low=y;
    }else if(frame<=AE_COVER_END){
        if(y<l->low)l->low=y;
        l->streak=y+AE_DELTA<=l->base?l->streak+1:0;
        if(l->streak>=3)l->dark=true;
        if(frame==AE_COVER_END)l->streak=0;
    }else{
        l->streak=y>=l->low+AE_DELTA?l->streak+1:0;
        if(l->streak>=3)l->clear=true;
    }
}

typedef enum { AE_PASS, AE_FAIL, AE_CANCEL, AE_HARDWARE_STOP, AE_IO_STOP } AeCaseResult;
typedef AeCaseResult (*AeCaseFn)(void *,char,unsigned);
typedef struct { unsigned passed,failed; AeCaseResult stop; } AeRun;

static inline AeRun ae_suite(char group,AeCaseFn execute,void *context)
{
    AeRun run={0};
    bool light=group=='L';
    bool product=group=='P'||group=='I';
    unsigned count=product?1:light?sizeof film_ae_light/sizeof *film_ae_light:sizeof film_ae_groups-1;
    for(unsigned g=0;g<count;g++){
        char current=product?group:light?film_ae_light[g][0]:film_ae_groups[g];
        if(!light&&group!='*'&&group!=current)continue;
        for(unsigned i=0;i<(group=='I'?1:product?FILM_FINAL_CASES:light?1:film_ae_counts[g]);i++){
            AeCaseResult result=execute(context,current,light?(unsigned)(film_ae_light[g][1]-'0'):i);
            if(result==AE_PASS)run.passed++;
            else if(result==AE_FAIL)run.failed++;
            else {
                if(result!=AE_CANCEL)run.failed++;
                run.stop=result;
                return run;
            }
        }
    }
    return run;
}

typedef bool (*AeScreen)(const char *,const char *,unsigned,unsigned,bool);
typedef enum { AE_INCOMPLETE, AE_DONE, AE_UNSAFE } AeResult;
typedef int (*AeGuide)(const FilmImage *,const char *,unsigned,float);
AeResult film_ae_run(char group,AeScreen screen,AeGuide guide,char result[80]);
#endif
