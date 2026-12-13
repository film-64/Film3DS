#ifndef FILM_AE_PROBE_H
#define FILM_AE_PROBE_H
#include "film_runtime_contract.h"
#include <stdint.h>
#include <stdbool.h>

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
typedef bool (*AeScreen)(const char *,const char *,unsigned,unsigned,bool);
typedef enum { AE_INCOMPLETE, AE_DONE, AE_UNSAFE } AeResult;
AeResult film_ae_run(char group, AeScreen screen, char result[80]);
#endif
