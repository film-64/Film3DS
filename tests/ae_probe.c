#include "ae_probe.h"
#include "camera_dr.h"
#include <assert.h>

static unsigned receives;
static bool unsafe_stop;
FilmStatus film_camera_measure(FilmCamera *cam,FilmFrame *frame,bool keep,FilmCaptureTiming *timing)
{
    (void)frame;(void)timing;
    assert(!keep && !cam->streaming && cam->dma_safe);
    receives++;
    cam->dma_safe=!unsafe_stop;
    return FILM_OK;
}

static unsigned calls;
static uint16_t order[10];
static bool inject(void *ctx,uint16_t address,uint16_t value)
{
    (void)ctx;(void)value;
    order[calls++]=address;
    return calls!=3 && calls!=4;
}
static unsigned seen[256][20];
static AeCaseResult simulate(void *ctx,char group,unsigned id)
{
    assert(id<20 && !seen[(unsigned)group][id]++);
    if(group=='A' && id==0)return AE_FAIL;
    if(group=='B' && id==3)return *(AeCaseResult *)ctx;
    return id==1?AE_FAIL:AE_PASS;
}
int main(void)
{
    FilmCamera cam={.dma_safe=true};
    FilmFrame frame={0};
    FilmCaptureTiming timing={0};
    for(unsigned i=0;i<32+FILM_AE_HOLD;i++)
        assert(ae_receive_one(&cam,&frame,&timing)==FILM_OK);
    unsafe_stop=true;
    assert(ae_receive_one(&cam,&frame,&timing)==FILM_STATE);
    assert(ae_receive_one(&cam,&frame,&timing)==FILM_STATE);
    assert(receives==33+FILM_AE_HOLD);
    assert(film_runtime_source_valid("film-ae-probe/v2"));
    assert(!film_runtime_source_valid("film-ae-probe/v1"));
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
    AeLight light={0},flat={0};
    for(unsigned i=1;i<=128;i++){
        ae_light_sample(&light,i,i>24&&i<=88?10:120);
        ae_light_sample(&flat,i,i==35?10:120);
    }
    assert(light.dark&&light.clear&&!flat.dark);
    AeCaseResult outcome=AE_FAIL;
    assert(film_runtime_source_valid("film-native-pair/v2"));
    assert(!film_runtime_source_valid("film-native-pair/v3"));
    unsigned levels=0;
    for(unsigned j=0;j<15;j++){
        assert(film_pair_levels[j]>=-5 && film_pair_levels[j]<=5);
        levels|=1u<<(film_pair_levels[j]+5);
    }
    assert(levels==2047 && film_pair_levels[14]==0);
    AeRun pair=ae_suite('I',simulate,&outcome);
    assert(pair.passed==1 && !pair.failed && seen['I'][0] && !seen['I'][1]);
    assert(FILM_PAIR_FRAMES==40 && sizeof film_pair_levels/sizeof *film_pair_levels==15);
    memset(seen,0,sizeof seen);
    AeRun quick=ae_suite('L',simulate,&outcome);
    assert(quick.passed==3&&quick.failed==1);
    assert(film_dr_select(3,0)==0&&film_dr_select(3,.005f)==1&&film_dr_select(3,.05f)==2);
    assert(film_dr_level(0,2)==-4&&film_dr_level(-4,2)==-5);
    assert(film_dr_curve(0,-4).shadows>film_dr_curve(0,-2).shadows);
    assert(film_dr_curve(-5,-5).shadows==0);
    assert(seen['B'][0]&&seen['B'][5]&&seen['B'][1]&&seen['C'][4]);
    memset(seen,0,sizeof seen);
    AeRun final=ae_suite('P',simulate,&outcome);
    assert(final.failed==1&&final.passed==5&&seen['P'][5]);
    memset(seen,0,sizeof seen);
    AeRun run=ae_suite('*',simulate,&outcome);
    assert(!seen['I'][0] && run.passed==46 && run.failed==7 && run.stop==AE_PASS);
    assert(seen['A'][1] && seen['B'][4] && seen['D'][6] && seen['F'][11]);
    for(outcome=AE_CANCEL;outcome<=AE_IO_STOP;outcome++){
        memset(seen,0,sizeof seen);
        run=ae_suite('*',simulate,&outcome);
        assert(run.stop==outcome && !seen['B'][4] && !seen['C'][0]);
    }
    memset(seen,0,sizeof seen);
    run=ae_suite('C',simulate,&outcome);
    assert(run.failed==1 && run.passed==7 && !seen['D'][0]);
}
