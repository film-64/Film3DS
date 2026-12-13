#include "ae_probe.h"
#include <assert.h>

static unsigned calls;
static uint16_t order[10];
static bool inject(void *ctx,uint16_t address,uint16_t value)
{
    (void)ctx;(void)value;
    order[calls++]=address;
    return calls!=3 && calls!=4;
}
int main(void)
{
    assert(film_runtime_source_valid("film-ae-probe/v1"));
    assert(!film_runtime_source_valid("film-ae-probe/v2"));
    uint16_t limits[]={0,24,16,128,32768,4},current[]={4,20,128};
    AePlan p;
    assert(!ae_plan(&p,'E',0,15,limits,current));
    assert(!ae_plan(&p,'B',6,15,limits,current));
    assert(!ae_plan(&p,'C',4,14,limits,current));
    assert(ae_plan(&p,'B',3,31,limits,current)&&p.count==1&&p.items[0].target==20);
    assert(ae_plan(&p,'B',5,15,limits,current)&&!p.count);
    assert(ae_plan(&p,'C',5,15,limits,current)&&p.count==5);
    assert(!ae_apply(&p,inject,NULL));
    assert(!ae_undo(&p,inject,NULL));
    assert(calls==6&&order[3]==0xa20d&&order[4]==0xa20c&&order[5]==0xa20b);
    current[0]=25;
    assert(!ae_plan(&p,'C',1,15,limits,current));
    current[0]=4;current[2]=513;
    assert(!ae_plan(&p,'C',5,15,limits,current));
    limits[5]=255;
    assert(!ae_plan(&p,'C',6,15,limits,current));
    assert(FILM_AE_HOLD>=128);
}
