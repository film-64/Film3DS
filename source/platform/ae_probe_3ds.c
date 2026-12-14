#ifdef FILM_AE_PROBE
#include "ae_probe.h"
#include "camera_dr.h"
#include "platform_camera.h"
#include <3ds.h>
#include <errno.h>
#include <sys/stat.h>
#include <stdlib.h>

#define ROOT_AE "sdmc:/3ds/Film3DS/debug/AE"
#define REQUIRE(expr) do { if (!(expr)) { fprintf(p->log,"failed %s:%d %s rc=%08lx\n",p->stage,__LINE__,#expr,(unsigned long)p->cam.last_result); return false; } } while(0)
#define OK(expr) REQUIRE((expr)==FILM_OK)

typedef struct {
    FilmCamera cam;
    FilmRegisterTransport reg;
    FILE *log,*regs,*frames,*cases;
    AeScreen screen;
    AeGuide guide;
    char dir[112],stage[40];
    unsigned frame,total;
    bool cancelled,unsafe,light;
    AeLight stimulus;
    uint16_t baseline[6],seq;
} Probe;

static bool access_reg(Probe *p,bool write,uint16_t address,uint16_t *v)
{
    bool mcu=address>=0x8000 || ((address>=0x2100 && address<0x2300) || address==0x2332);
    FilmRegisterTransport *reg=p->cam.exposure_requested?&p->cam.exposure_transport:&p->reg;
    if(reg==&p->reg&&!reg->register_handle) OK(film_camera_open_register_session(reg));
    FilmStatus s=film_register_access(reg,write,mcu,address,v);
    fprintf(p->regs,"%s,%u,%llu,%s,%s,%04X,%u,%d,%08lX\n",p->stage,p->frame,
        (unsigned long long)osGetTime(),write?"W":"R",mcu?"MCU":"REG",address,*v,s,
        (unsigned long)reg->native_result);
    return s==FILM_OK;
}

static bool read_reg(Probe *p,uint16_t a,uint16_t *v)
{
    *v=0;
    return access_reg(p,false,a,v);
}

static bool set_checked(void *ctx,uint16_t a,uint16_t v)
{
    Probe *p=ctx;
    if (!p->cam.initialized || p->cam.streaming || !p->cam.dma_safe || p->cam.preview_event) return false;
    uint16_t actual;
    bool wrote=access_reg(p,true,a,&v);
    return read_reg(p,a,&actual) && wrote && actual==v;
}

static bool flags(Probe *p,FilmCameraAutoState *s)
{
    bool verbose=atomic_exchange(&p->cam.debug_mode,false);
    *s=film_camera_auto_state(&p->cam);
    atomic_store(&p->cam.debug_mode,verbose);
    fprintf(p->regs,"%s,%u,%llu,R,CAMU,001A,%d,%d,%08lX\n%s,%u,%llu,R,CAMU,001C,%d,%d,%08lX\n",
        p->stage,p->frame,(unsigned long long)osGetTime(),s->exposure,R_FAILED((Result)s->exposure_result),(unsigned long)s->exposure_result,
        p->stage,p->frame,(unsigned long long)osGetTime(),s->white_balance,R_FAILED((Result)s->white_balance_result),(unsigned long)s->white_balance_result);
    return R_SUCCEEDED((Result)s->exposure_result)&&R_SUCCEEDED((Result)s->white_balance_result);
}

static bool snapshot(Probe *p)
{
    static const uint16_t addresses[]={0xa102,0xa103,0xa104,0xa111,0xa11d,0xa11e,0xa11f,
        0xa202,0xa203,0xa206,0xa207,0xa20b,0xa20c,0xa20d,0xa20e,0x2212,0xa217,0xa218,
        0xa21b,0xa21c,0x221f,0xa24a,0xa24b,0xa24c,0xa24f,0x300a,0x300c,0x3012,0x3014,
        0x3056,0x3058,0x305a,0x305c,0x32d4,0x32d6,0x32d8,0x32da,0xa34e,0xa34f,0xa350,0xa355};
    FilmCameraAutoState s;
    REQUIRE(flags(p,&s));
    uint16_t v;
    for (unsigned i=0;i<sizeof addresses/sizeof *addresses;i++) REQUIRE(read_reg(p,addresses[i],&v));
    return !ferror(p->regs);
}

static bool stats(Probe *p,FilmImage im,FilmCaptureTiming t,u64 tick,s64 vs,Result vr)
{
    static const uint16_t fast[]={0xa102,0xa21b,0xa21c,0x221f,0x300a,0x3012,
        0x3056,0x3058,0x305a,0x305c,0x32d4,0x32d6,0x32d8,0x32da};
    FilmCameraAutoState s;
    REQUIRE(flags(p,&s));
    uint16_t v[sizeof fast/sizeof *fast];
    for (unsigned i=0;i<sizeof fast/sizeof *fast;i++) REQUIRE(read_reg(p,fast[i],&v[i]));
    unsigned hist[256]={0},sum=0,center=0,corner[4]={0},w=im.width,h=im.height;
    for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++){
        unsigned l=im.pixels[2*(y*w+x)];
        hist[l]++; sum+=l;
        if(x>=w*3/8 && x<w*5/8 && y>=h*3/8 && y<h*5/8) center+=l;
        if((x<w/4||x>=3*w/4)&&(y<h/4||y>=3*h/4)) corner[(x>=w/2)+2*(y>=h/2)]+=l;
    }
    FILE *f=p->frames;
    fprintf(f,"%s,%u,%llu,%llu,%lld,%08lX,%u,%u,%u,%d,%d",p->stage,p->frame,
        (unsigned long long)osGetTime(),(unsigned long long)tick,(long long)vs,(unsigned long)vr,
        t.arm_us,t.wait_us,t.total_us,s.exposure,s.white_balance);
    for(unsigned i=0;i<sizeof fast/sizeof *fast;i++) fprintf(f,",%u",v[i]);
    double n=w*h;
    if(p->light&&strstr(p->stage,"_light"))ae_light_sample(&p->stimulus,p->frame,sum/(w*h));
    fprintf(f,",%u,%u,%.4f,%.4f",w,h,sum/n,center*16/n);
    for(int i=0;i<4;i++) fprintf(f,",%.4f",corner[i]*16/n);
    unsigned dark=0,clip=0;
    for(int i=0;i<256;i++){if(i<=8)dark+=hist[i];if(i>=250)clip+=hist[i];}
    fprintf(f,",%.7f,%.7f,",clip/n,dark/n);
    for(int i=0;i<256;i++)fprintf(f,"%u%c",hist[i],i==255?'\n':' ');
    return !ferror(f)&&!ferror(p->regs);
}

static bool preview(Probe *p,FilmImage im)
{
    char path[180];
    if(!strncmp(p->stage,"I_pair_",7)){
        if(im.width!=640||im.height!=480||im.format!=FILM_YUYV)return false;
        snprintf(path,sizeof path,"%s/%s.yuyv",p->dir,p->stage);
        FILE *file=fopen(path,"wb");
        if(!file)return false;
        bool complete=fwrite(im.pixels,640*480*2,1,file)==1;
        return fclose(file)==0 && complete;
    }
    snprintf(path,sizeof path,"%s/%s.pgm",p->dir,p->stage);
    FILE *f=fopen(path,"wb");
    if (!f) return false;
    fprintf(f,"P5\n%u %u\n255\n",im.width,im.height);
    unsigned char row[640];
    for(unsigned y=0;y<im.height;y++){
        for(unsigned x=0;x<im.width;x++)row[x]=im.pixels[2*(y*im.width+x)];
        if(fwrite(row,1,im.width,f)!=im.width){fclose(f);return false;}
    }
    return fclose(f)==0;
}

static bool display(Probe *p,const char *msg,unsigned n,bool wait)
{
    if(p->screen(p->stage,msg,p->frame,n,wait))return true;
    p->cancelled=true;
    return false;
}

static bool sample(Probe *p,const char *name,unsigned n,bool vary)
{
    snprintf(p->stage,sizeof p->stage,"%s",name);
    p->frame=0;
    REQUIRE(snapshot(p));
    FilmCamera *c=&p->cam;
    for(unsigned i=0;i<n;i++){
        p->frame=i+1;
        if(p->light && vary){
            if(!(i%4)){
                char prompt[48];
                const char *cue=i<AE_OPEN_END?"LENS CLEAR":i<AE_COVER_END?"COVER BOTH LENSES":"UNCOVER NOW";
                snprintf(prompt,sizeof prompt,"%s   Y %u",cue,p->stimulus.y);
                REQUIRE(display(p,prompt,n,false));
            }
        }else if(!(i%8)) REQUIRE(display(p,!vary?"Hold still":i<n/3?"Cover lens":i<2*n/3?"Uncover lens":"Cover lens",n,false));
        FilmFrame frame={0};
        FilmCaptureTiming t={0};
        bool settling=c->exposure_requested&&!c->exposure.ready;
        atomic_store(&c->debug_mode,false);
        FilmStatus s=ae_receive_one(c,&frame,&t);
        u64 tick=svcGetSystemTick();
        atomic_store(&c->debug_mode,true);
        s64 vs=0;
        if(s!=FILM_OK){
            fprintf(p->log,"DMA failure %s %u %d %08lx\n",name,i+1,s,(unsigned long)c->last_result);
            film_frame_free(&frame);
            return false;
        }
        Result vr=CAMU_GetLatestVsyncTiming(&vs,c->port,1);
        p->total++;
        bool good=stats(p,frame.source,t,tick,vs,vr);
        if(good && i+1==n) good=preview(p,frame.source);
        film_frame_free(&frame);
        REQUIRE(good);
        if(settling) OK(film_camera_progress_manual_exposure(c));
    }
    REQUIRE(snapshot(p));
    return !fflush(p->frames)&&!fflush(p->regs)&&!fflush(p->log);
}

static bool raw_pair(Probe *p)
{
    char path[180];
    snprintf(path,sizeof path,"%s/%s.dng",p->dir,p->stage);
    FilmFrame frame={0};
    frame.recipe=film_default_recipe();
    film_register_close(&p->reg);
    fprintf(p->log,"RAW start stage=%s ms=%llu\n",p->stage,(unsigned long long)osGetTime());
    OK(film_camera_prepare_raw(&p->cam,p->log));
    FilmRawCaptureResult r=film_camera_capture_raw(&p->cam,&frame,p->log);
    fprintf(p->log,"%s raw=%d valid=%d restore=%d outcome=%d\n",p->stage,r.capture_status,r.raw_valid,r.restore_status,r.camera_outcome);
    bool ok=r.raw_valid && film_raw_capture_status(r)==FILM_OK && film_frame_write(path,&frame)==FILM_OK;
    film_frame_free(&frame);
    REQUIRE(ok);
    return snapshot(p);
}

static bool native(Probe *p)
{
    film_register_close(&p->reg);
    OK(film_camera_set_zoom(&p->cam,1));
    OK(film_camera_select_exposure_mode(&p->cam,FILM_EXPOSURE_NATIVE_AE,0,film_ae_region_default(),p->log));
    return true;
}

static bool envelope(Probe *p,uint16_t limits[6],uint16_t *seq)
{
    FilmCameraAutoState s;
    uint16_t chip,cmd,state;
    REQUIRE(flags(p,&s)&&s.exposure&&s.white_balance);
    REQUIRE(read_reg(p,0,&chip)&&chip==FILM_HW_CHIP);
    REQUIRE(read_reg(p,0xa103,&cmd)&&cmd==0&&read_reg(p,0xa104,&state)&&state==3);
    REQUIRE(read_reg(p,0xa102,seq)&&(*seq&1));
    for(int i=0;i<6;i++) REQUIRE(read_reg(p,film_ae_limits[i],limits+i));
    OK(film_camera_verify_native_ae(&p->cam,&p->reg));
    return true;
}

static bool toggle(Probe *p,bool ae,bool on)
{
    Result rc=ae?CAMU_SetAutoExposure(SELECT_OUT1,on):CAMU_SetAutoWhiteBalance(SELECT_OUT1,on);
    fprintf(p->log,"CAMU %s=%d %08lx\n",ae?"AE":"AWB",on,(unsigned long)rc);
    return R_SUCCEEDED(rc);
}

static bool guide_scene(Probe *p,const char *stage,const char *prompt)
{
    snprintf(p->stage,sizeof p->stage,"%s",stage);
    p->frame=0;
    REQUIRE(snapshot(p));
    for(;;){
        FilmFrame frame={0};
        FilmCaptureTiming t={0};
        atomic_store(&p->cam.debug_mode,false);
        FilmStatus s=ae_receive_one(&p->cam,&frame,&t);
        atomic_store(&p->cam.debug_mode,true);
        if(s!=FILM_OK){film_frame_free(&frame);return false;}
        u64 tick=svcGetSystemTick();
        s64 vs=0;
        Result vr=CAMU_GetLatestVsyncTiming(&vs,p->cam.port,1);
        unsigned sum=0,high=0,n=frame.source.width*frame.source.height;
        for(unsigned i=0;i<n;i++){
            unsigned y=frame.source.pixels[i*2];
            sum+=y;
            high+=y>=250;
        }
        uint16_t coarse=0,core=0,digital=0,seq=0;
        bool proof=read_reg(p,0x3012,&coarse)&&read_reg(p,0x3056,&core)&&
                   read_reg(p,0x221f,&digital)&&read_reg(p,0xa102,&seq);
        if(!proof){film_frame_free(&frame);return false;}
        fprintf(p->log,"transition=%s tick=%llu ms=%llu y=%u high=%u coarse=%u core=%u dg=%u seq=%u\n",
                stage,(unsigned long long)tick,(unsigned long long)osGetTime(),sum/n,high,coarse,core,digital,seq);
        int action=p->guide(&frame.source,prompt,sum/n,(float)high/n);
        if(action>0){
            p->frame=1;
            p->total++;
            bool good=stats(p,frame.source,t,tick,vs,vr)&&preview(p,frame.source);
            film_frame_free(&frame);
            fprintf(p->log,"guide=%s y=%u highlights=%.6f auto=%u\n",stage,sum/n,(double)high/n,
                    film_dr_select(3,(float)high/n));
            return good&&snapshot(p);
        }
        film_frame_free(&frame);
        if(action<0){p->cancelled=true;return false;}
    }
}

static bool switch_lock(Probe *p,bool on,FilmAeRegion region)
{
    film_register_close(&p->reg);
    OK(film_camera_set_ael(&p->cam,on,region));
    return true;
}

static bool double_raw(Probe *p,const char *prefix)
{
    char name[40];
    for(int i=0;i<2;i++){
        snprintf(name,sizeof name,"%s_%d",prefix,i);
        REQUIRE(sample(p,name,3,false)&&raw_pair(p));
    }
    return true;
}

static bool final_case(Probe *p,unsigned id)
{
    FilmAeRegion full=film_ae_region_default();
    FilmCamera *c=&p->cam;
    char name[40];
    if(id<3){
        if(!id)REQUIRE(guide_scene(p,"P0_window","Bright window + dark room"));
        film_register_close(&p->reg);
        OK(film_camera_configure_native_ae(c,film_dr_level(0,id),full));
        snprintf(name,sizeof name,"P%u_settle",id);
        REQUIRE(sample(p,name,24,false));
        snprintf(name,sizeof name,"P%u_dr",id);
        return double_raw(p,name);
    }
    if(id==3){
        REQUIRE(sample(p,"P3_before",8,false)&&switch_lock(p,true,full));
        REQUIRE(sample(p,"P3_locked",8,false));
        REQUIRE(guide_scene(p,"P3_move","Reframe: darker subject"));
        REQUIRE(double_raw(p,"P3_burst"));
        OK(film_camera_set_zoom(c,2));
        REQUIRE(sample(p,"P3_zoom",8,false));
        OK(film_camera_set_zoom(c,1));
        REQUIRE(sample(p,"P3_return",8,false));
        REQUIRE(guide_scene(p,"P3_cover","Cover BOTH rear lenses"));
        REQUIRE(double_raw(p,"P3_black"));
        REQUIRE(guide_scene(p,"P3_clear","Uncover / aim at window"));
        REQUIRE(sample(p,"P3_hold",128,false));
        REQUIRE(switch_lock(p,false,film_ae_metering_region(FILM_AE_CENTER)));
        return sample(p,"P3_unlock_center",40,false);
    }
    if(id==4){
        for(unsigned i=0;i<FILM_LOCK_CYCLES;i++){
            snprintf(name,sizeof name,"P4_%02u_lock",i);
            REQUIRE(switch_lock(p,true,full)&&sample(p,name,2,false));
            snprintf(name,sizeof name,"P4_%02u_free",i);
            REQUIRE(switch_lock(p,false,full)&&sample(p,name,3,false));
        }
        return true;
    }
    REQUIRE(guide_scene(p,"P5_cover","Cover BOTH again / noise"));
    REQUIRE(sample(p,"P5_dark",32,false)&&double_raw(p,"P5_black"));
    REQUIRE(guide_scene(p,"P5_clear","Uncover / bright window"));
    return sample(p,"P5_return",40,false);
}

#include "native_pair.inc"

static bool experiment(Probe *p,char group,unsigned id,AePlan *plan)
{
    FilmCamera *c=&p->cam;
    char name[40];
    if(group=='I'){
        film_camera_log_calibration(p->log);
        REQUIRE(pair_factory(p));
        FilmYuv matrix=FILM_601_FULL;
        FilmStatus status=film_camera_yuv_matrix(c,&matrix);
        fprintf(p->log,"pair_yuv status=%d matrix=%u\n",status,(unsigned)matrix);
        for(unsigned j=0;j<sizeof film_pair_levels/sizeof *film_pair_levels;j++){
            if(j && film_pair_levels[j]!=film_pair_levels[j-1]){
                film_register_close(&p->reg);
                OK(film_camera_configure_native_ae(c,film_pair_levels[j],film_ae_region_default()));
            }
            snprintf(name,sizeof name,"I_pair_%u",j);
            REQUIRE(sample(p,name,FILM_PAIR_FRAMES,false));
            REQUIRE(c->native_ae_level==film_pair_levels[j]);
            OK(film_camera_verify_native_ae(c,&p->reg));
            REQUIRE(pair_audit(p,"before")&&snapshot(p));
            REQUIRE(raw_pair(p));
            REQUIRE(pair_audit(p,"after"));
        }
        return true;
    }
    if(group=='P')return final_case(p,id);
    if(group=='A'){
        if(id<2){
            REQUIRE(toggle(p,id==0,false)&&sample(p,id?"A_awb_off":"A_ae_off",16,false));
            REQUIRE(toggle(p,id==0,true)&&sample(p,id?"A_awb_on":"A_ae_on",16,false));
        }else if(id<13){
            int ev=(int)id-7;
            film_register_close(&p->reg);
            OK(film_camera_configure_native_ae(c,ev,film_ae_region_default()));
            snprintf(name,sizeof name,"A_level_%+d",ev);
            REQUIRE(sample(p,name,20,false));
        }else if(id<17){
            FilmAeRegion regions[]={film_ae_metering_region(FILM_AE_CENTER),{0,0,320,240},
                                    {560,420,80,60},film_ae_region_default()};
            film_register_close(&p->reg);
            OK(film_camera_configure_native_ae(c,0,regions[id-13]));
            snprintf(name,sizeof name,"A_meter_%u",id-13);
            REQUIRE(sample(p,name,20,false));
        }else if(id==17){
            REQUIRE(display(p,"Cover lens first",0,true)&&sample(p,"A_light",128,true));
            REQUIRE(display(p,"Uncover lens",0,true)&&sample(p,"A_restart",24,false));
        }else if(id==18){
            OK(film_camera_set_zoom(c,2));
            REQUIRE(sample(p,"A_zoom2",16,false));
            OK(film_camera_set_zoom(c,1));
            REQUIRE(sample(p,"A_zoom1",24,false));
        }else{
            REQUIRE(sample(p,"A_raw",24,false)&&raw_pair(p)&&sample(p,"A_return",20,false));
        }
    } else if(group=='D'){
        int ev=FILM_HW_MIN+(int)id;
        film_register_close(&p->reg);
        OK(film_camera_select_exposure_mode(c,FILM_EXPOSURE_MANUAL,0,film_ae_region_default(),p->log));
        snprintf(name,sizeof name,"D_init_%+d",ev);
        REQUIRE(sample(p,name,24,false)&&c->exposure.ready);
        OK(film_camera_set_control(c,FILM_CAM_EXPOSURE,ev));
        snprintf(name,sizeof name,"D_step_%+d",ev);
        REQUIRE(sample(p,name,20,false)&&c->exposure.ready&&raw_pair(p));
        snprintf(name,sizeof name,"D_return_%+d",ev);
        REQUIRE(sample(p,name,8,false));
    } else if(group=='F'){
        int ev=-(int)(id%3);
        film_register_close(&p->reg);
        OK(film_camera_configure_native_ae(c,ev,film_ae_region_default()));
        snprintf(name,sizeof name,"F_scene_%u_level_%d",id/3,ev);
        REQUIRE(sample(p,name,40,false)&&raw_pair(p));
    } else {
        uint16_t current[3];
        REQUIRE(read_reg(p,0xa21b,current)&&read_reg(p,0xa21c,current+1)&&read_reg(p,0x221f,current+2));
        REQUIRE(ae_plan(plan,group,id,p->seq,p->baseline,current));
        snprintf(p->stage,sizeof p->stage,"%c%u_apply",group,id);
        p->frame=0;
        REQUIRE(ae_apply(plan,set_checked,p));
        if(group=='B'&&id==5) REQUIRE(toggle(p,true,false));
        if(p->light){
            p->stimulus=(AeLight){0};
            snprintf(name,sizeof name,"%c%u_light",group,id);
            REQUIRE(sample(p,name,FILM_AE_HOLD,true));
            AeLight l=p->stimulus;
            fprintf(p->log,"stimulus=%c%u base=%u low=%u dark=%d clear=%d\n",group,id,l.base,l.low,l.dark,l.clear);
            return l.dark&&l.clear;
        }
        snprintf(name,sizeof name,"%c%u_fixed",group,id);
        REQUIRE(sample(p,name,FILM_AE_HOLD,false));
        snprintf(name,sizeof name,"%c%u_vary",group,id);
        REQUIRE(sample(p,name,FILM_AE_HOLD,true));
    }
    return true;
}

static bool recover(Probe *p,AePlan *plan)
{
    FilmCamera *c=&p->cam;
    REQUIRE(c->initialized);
    if(c->streaming){
        Result rc=film_camera_stop_port(c->port,p->log,&c->dma_safe);
        if(R_FAILED(rc)){film_camera_abandon(c);return false;}
        c->streaming=false;
    }
    REQUIRE(c->dma_safe);
    if(c->ae_locked){
        film_register_close(&p->reg);
        OK(film_camera_set_ael(c,false,film_ae_region_default()));
    }
    bool undone=ae_undo(plan,set_checked,p);
    // C7 observes release without another CAMU level/window command.
    if(strcmp(p->stage,"C7_restore")) REQUIRE(native(p));
    uint16_t limits[6],seq;
    REQUIRE(envelope(p,limits,&seq));
    REQUIRE(undone&&seq==p->seq&&!memcmp(limits,p->baseline,sizeof limits));
    return true;
}

static bool checkpoint(Probe *p)
{
    FILE *files[]={p->log,p->regs,p->frames,p->cases};
    for(unsigned i=0;i<4;i++)if(fflush(files[i])||ferror(files[i]))return false;
    return true;
}

static AeCaseResult run_case(void *context,char group,unsigned id)
{
    Probe *p=context;
    static const char *scenes[]={"Backlit subject","High contrast","Bright sky","Indoor window"};
    char name[40],last[40];
    snprintf(name,sizeof name,"%c%u_seed",group,id);
    strcpy(p->stage,name);
    p->frame=0;
    if(group=='I'){
        if(!display(p,"Hold still / 15 RAW pairs",0,true))return AE_CANCEL;
    }else if(group=='F'&&id%3==0){
        if(!display(p,scenes[id/3],0,true))return AE_CANCEL;
    }else if(group=='D'&&!id){
        if(!display(p,"Fixed light / gray card",0,true))return AE_CANCEL;
    }else if(!display(p,"Lens clear / steady light",0,false))return AE_CANCEL;

    FilmCamera *c=&p->cam;
    *c=(FilmCamera){.runtime_log=p->log};
    atomic_store(&c->debug_mode,true);
    AePlan plan={0};
    bool opened=film_camera_open(c,FILM_YUYV,FILM_CAMERA_REAR1)==FILM_OK;
    bool baseline=opened&&film_camera_request_15fps(c)==FILM_OK&&native(p)&&
        sample(p,name,32,false)&&envelope(p,p->baseline,&p->seq);
    if(baseline){
        snprintf(p->stage,sizeof p->stage,"%c%u_setup",group,id);
        p->frame=0;
    }
    bool ok=baseline&&experiment(p,group,id,&plan);
    strcpy(last,p->stage);
    unsigned frame=p->frame;
    fprintf(p->log,"case=%c%u last=%s frame=%u success=%d rc=%08lx\n",
            group,id,last,frame,ok,(unsigned long)c->last_result);
    snprintf(p->stage,sizeof p->stage,"%c%u_restore",group,id);
    p->frame=0;
    // Preflight only uses native setup and reads. No experiment can run before
    // its baseline is complete. Close the camera and check DMA in either case.
    bool restored=baseline&&recover(p,&plan);
    if(restored&&!snapshot(p)){
        if(ok){strcpy(last,p->stage);frame=p->frame;}
        ok=false;
    }
    if(ok&&restored){
        snprintf(name,sizeof name,"%c%u_release",group,id);
        unsigned n=(group=='B'||group=='C')?40:8;
        ok=display(p,"Uncover lens",0,false)&&sample(p,name,n,false);
        uint16_t limits[6],seq;
        if(ok)restored=envelope(p,limits,&seq)&&seq==p->seq&&!memcmp(limits,p->baseline,sizeof limits);
        else {
            strcpy(last,p->stage);
            frame=p->frame;
            restored=recover(p,&plan);
        }
    }
    film_register_close(&p->reg);
    film_camera_close(c);
    p->unsafe=(baseline&&!restored)||!c->dma_safe;
    const char *status=p->unsafe?"unsafe":p->cancelled?"cancelled":ok?"pass":"fail";
    fprintf(p->log,"case=%c%u restore_verified=%d\n",group,id,restored&&!p->unsafe);
    fprintf(p->cases,"%c%u,%s,%s,%u,%s\n",group,id,status,last,frame,
            p->unsafe?"unverified":baseline?"verified":"preflight_closed");
    bool saved=checkpoint(p);
    if(p->unsafe)return AE_HARDWARE_STOP;
    if(!saved)return AE_IO_STOP;
    if(p->cancelled)return AE_CANCEL;
    return ok?AE_PASS:AE_FAIL;
}

static FILE *output(Probe *p,const char *file)
{
    char path[180];
    snprintf(path,sizeof path,"%s/%s",p->dir,file);
    return fopen(path,"wb");
}

AeResult film_ae_run(char group,AeScreen screen,AeGuide guide,char result[80])
{
    Probe state={.screen=screen,.guide=guide,.light=group=='L'},*p=&state;
    strcpy(result,"SD error / no run");
    if(group=='I'&&!film_runtime_source_valid("film-native-pair/v2"))return AE_INCOMPLETE;
    if(group=='P'&&(!guide||!film_runtime_source_valid("film-ae-final/v1")))return AE_INCOMPLETE;
    if(!film_runtime_source_valid("film-ae-probe/v2")||!group||
       (group!='*'&&group!='L'&&group!='P'&&group!='I'&&!strchr(film_ae_groups,group)))return AE_INCOMPLETE;
    if(mkdir("sdmc:/3ds/Film3DS/debug",0777)&&errno!=EEXIST)return false;
    if(mkdir(ROOT_AE,0777)&&errno!=EEXIST)return false;
    snprintf(p->dir,sizeof p->dir,ROOT_AE "/%llu_%c",(unsigned long long)osGetTime(),group=='*'?'X':group);
    if(mkdir(p->dir,0777))return false;
    p->log=output(p,"operations.log");
    p->regs=output(p,"registers.csv");
    p->frames=output(p,"frames.csv");
    p->cases=output(p,"cases.csv");
    AeRun run={0};
    bool ok=p->log&&p->regs&&p->frames&&p->cases;
    if(ok){
        fputs("AE receive=single_stop_per_frame\n",p->log);
        setvbuf(p->regs,NULL,_IOFBF,65536);
        setvbuf(p->frames,NULL,_IOFBF,65536);
        fputs("stage,frame,ms,op,bus,address,value,status,rc\n",p->regs);
        fputs("stage,frame,ms,tick,vsync,vsync_rc,arm_us,wait_us,dma_us,ae,awb,seq,idx,vg,dg,lines,coarse,gr,r,b,gb,isp0,isp1,isp2,isp3,width,height,y,center,tl,tr,bl,br,clip,dark,hist\n",p->frames);
        fputs("case,status,last_stage,frame,recovery\n",p->cases);
        ok=checkpoint(p);
        if(ok)run=ae_suite(group,run_case,p);
        if(run.stop!=AE_PASS)ok=false;
    }
    FILE *files[]={p->log,p->regs,p->frames,p->cases};
    for(unsigned i=0;i<4;i++)if(files[i]){
        if(ferror(files[i]))ok=false;
        if(fclose(files[i]))ok=false;
    }
    FILE *summary=output(p,"summary.json");
    if(summary){
        int n=fprintf(summary,"{\"source\":\"%s\",\"group\":\"%c\",\"complete\":%s,\"passed\":%u,\"failed\":%u,\"frames\":%u,\"cancelled\":%s,\"restore_unverified\":%s,\"last\":\"%s\"}\n",
            group=='I'?"film-native-pair/v2":"film-ae-probe/v2",group,ok?"true":"false",run.passed,run.failed,p->total,p->cancelled?"true":"false",p->unsafe?"true":"false",p->stage);
        if(fclose(summary)||n<0)ok=false;
    }else ok=false;
    snprintf(result,80,"%s   %u OK   %u failed",p->unsafe?"Unsafe":ok?"Done":p->cancelled?"Stopped":"SD error",
             run.passed,run.failed);
    return p->unsafe?AE_UNSAFE:ok?AE_DONE:AE_INCOMPLETE;
}
#endif
