#ifdef FILM_AE_PROBE
#include "pica_suite.h"
#include "pica_shader.h"
#include "gpu_layout.h"
#include "film_runtime_contract.h"
#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
enum {S=256, NV=3*PN+32};
typedef struct {float x,y,z,w,u,v,s,t,a,b,r,g,blue,alpha;} Vertex;
typedef struct {
    DVLB_s *bin;
    shaderProgram_s program;
    bool program_ok;
    Vertex *v;
    C3D_Tex tex[5];
    unsigned allocated;
    bool large;
    C3D_RenderTarget *dest,*scratch;
    uint8_t *read;
    C3D_TexEnv last[6];
    bool cached;
} Lab;
static uint64_t tick(void){return svcGetSystemTick();}
static uint64_t us(uint64_t t){return t/SYSCLOCK_ARM11*1000000+t%SYSCLOCK_ARM11*1000000/SYSCLOCK_ARM11;}
static void release(Lab *l,void (*restore_units)(void))
{
    C2D_Prepare();
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,GPU_ONE,GPU_ZERO);
    restore_units();
    if(l->scratch)C3D_RenderTargetDelete(l->scratch);
    if(l->dest)C3D_RenderTargetDelete(l->dest);
    for(unsigned i=0;i<5;i++)if(l->allocated&(1u<<i))C3D_TexDelete(l->tex+i);
    if(l->program_ok)shaderProgramFree(&l->program);
    if(l->bin)DVLB_Free(l->bin);
    if(l->read)linearFree(l->read);
    if(l->v)linearFree(l->v);
}
static bool init(Lab *l)
{
    l->bin=DVLB_ParseFile((u32*)film_pica_shader,film_pica_shader_len);
    if(!l->bin || R_FAILED(shaderProgramInit(&l->program)))return false;
    l->program_ok=true;
    if(R_FAILED(shaderProgramSetVsh(&l->program,&l->bin->DVLE[0])))return false;
    l->v=linearMemAlign(NV*sizeof(Vertex),128);
    l->large=l->v!=NULL;
    if(!l->large)l->v=linearMemAlign(162*sizeof(Vertex),128);
    l->read=linearMemAlign(S*S*4,128);
    if(!l->v||!l->read)return false;
    for(unsigned i=0;i<5;i++){
        C3D_Tex *t=l->tex+i;
        if(!(i==4?C3D_TexInitVRAM(t,S,S,GPU_RGBA8):C3D_TexInit(t,i==3?512:S,S,GPU_RGBA8)))continue;
        l->allocated|=1u<<i;
        C3D_TexSetFilter(t,i==3?GPU_LINEAR:GPU_NEAREST,i==3?GPU_LINEAR:GPU_NEAREST);
        C3D_TexSetWrap(t,GPU_CLAMP_TO_EDGE,GPU_CLAMP_TO_EDGE);
        if(i!=4)memset(t->data,0,t->size);
    }
    if(l->allocated&16)l->scratch=C3D_RenderTargetCreateFromTex(l->tex+4,GPU_TEXFACE_2D,0,-1);
    l->dest=C3D_RenderTargetCreate(S,S,GPU_RB_RGBA8,-1);
    return l->dest!=NULL;
}
static void store(C3D_Tex *t,unsigned x,unsigned y,unsigned r,unsigned g,unsigned b)
{
    uint8_t *d=(uint8_t*)t->data+film_gpu_texel_offset(x,y,t->width,t->height);
    d[0]=255;d[1]=b;d[2]=g;d[3]=r;
}
static void upload_table(Lab *l,PMode m,const PTable *t)
{
    if(m==RAW_GAIN||m==POST_GAIN){
        for(unsigned i=0;i<1024;i++){
            unsigned a=p_byte(t->gains[i]*.5f);
            store(l->tex+1,i%256,i/256,a,a,a);
        }
        C3D_TexFlush(l->tex+1);
    }
    unsigned n=t->side;
    if(!n)return;
    for(unsigned z=0;z<n;z++)for(unsigned y=0;y<n;y++)for(unsigned x=0;x<n;x++){
        FilmRgb a=t->cube[(z*n+y)*n+x];
        store(l->tex+3,(z%8)*n+x,(z/8)*n+y,p_byte(a.r),p_byte(a.g),p_byte(a.b));
    }
    C3D_TexFlush(l->tex+3);
}
static Vertex vertex(float x,float y,float u,float v)
{
    return (Vertex){x/128-1,1-y/128,-.5f,1,u,v,u,v,u,v,1,1,1,1};
}
static void rect(Vertex *d,float x,float y,float width,float height,float r,float g,float b)
{
    for(unsigned i=0;i<6;i++){
        float px=x+((i==1||i==4||i==5)?width:0);
        float py=y+((i==2||i==3||i==5)?height:0);
        d[i]=vertex(px,py,px/S,1-py/S);
        d[i].r=r;d[i].g=g;d[i].blue=b;
    }
}
static void uv(float *u,float *v,unsigned n,unsigned z,float r,float g)
{
    *u=((z%8)*n+r+.5f)/512;
    *v=1-((z/8)*n+g+.5f)/256;
}
static unsigned pack(Lab *l,PMode m,const PTable *t,const FilmRgb *src)
{
    bool dynamic=m>=RAW_GAIN;
    for(unsigned i=0;i<PN;i++){
        unsigned x=i%PW,y=i/PW;
        FilmRgb a=src[i];
        if(m<CUBE17)store(l->tex,x,y,p_byte(a.r),p_byte(a.g),p_byte(a.b));
        if(m==GRAIN3||m==GRAIN_SPLIT)for(unsigned j=0;j<2;j++){
            unsigned c=p_noise(i,j);store(l->tex+1+j,x,y,c,c,c);
        }
        if(!dynamic)continue;
        Vertex v=vertex(x,y,(x+.5f)/S,1-(y+.5f)/S);
        if(m>=CUBE17){
            if(t->shaped)a=(FilmRgb){sqrtf(2*fmaxf(a.r,0)),sqrtf(2*fmaxf(a.g,0)),sqrtf(2*fmaxf(a.b,0))};
            float k=(t->side-1)/t->limit;
            float r=fminf(t->limit,fmaxf(0,a.r))*k,g=fminf(t->limit,fmaxf(0,a.g))*k;
            float b=fminf(t->limit,fmaxf(0,a.b))*k;
            unsigned z=(unsigned)b;if(z==t->side-1)z--;
            uv(&v.u,&v.v,t->side,z,r,g);uv(&v.s,&v.t,t->side,z+1,r,g);
            v.r=v.g=v.blue=b-z;
        }else{
            unsigned j=(unsigned)(fminf(1,fmaxf(0,p_luma(a)))*1023+.5f);
            v.s=(j%256+.5f)/S;v.t=1-(j/256+.5f)/S;
        }
        /* Exactly one pixel center per triangle. No dependent fetch in TEV. */
        Vertex *d=l->v+i*3;
        d[0]=d[1]=d[2]=v;d[1].x+=1.5f/128;d[2].y-=1.5f/128;
    }
    unsigned n=dynamic?PN*3:6;
    if(m==BATCH||m==DIRTY){
        n=144;for(unsigned k=0;k<24;k++)rect(l->v+6*k,0,k*5,PW,5,1,1,1);
    }else if(!dynamic)rect(l->v,0,0,PW,PH,1,1,1);
    rect(l->v+n,S-2,0,2,2,1,0,0);
    rect(l->v+n+6,0,S-2,2,2,0,1,0);
    rect(l->v+n+12,S-2,S-2,2,2,0,0,1);
    return n;
}
static void configure(Lab *l,const PPass *pass,bool diff,PTime *tm)
{
    static const GPU_COMBINEFUNC func[]={GPU_REPLACE,GPU_MODULATE,GPU_MULTIPLY_ADD,GPU_SUBTRACT,GPU_INTERPOLATE};
    static const GPU_TEVSRC src[]={GPU_TEXTURE0,GPU_TEXTURE1,GPU_TEXTURE2,GPU_PREVIOUS,GPU_CONSTANT,GPU_PRIMARY_COLOR};
    static const GPU_TEVOP_RGB channel[]={GPU_TEVOP_RGB_SRC_COLOR,GPU_TEVOP_RGB_SRC_R,GPU_TEVOP_RGB_SRC_G,GPU_TEVOP_RGB_SRC_B};
    for(unsigned i=0;i<6;i++){
        C3D_TexEnv e={0};C3D_TexEnvInit(&e);
        if(i<pass->count){
            PStage s=pass->ops[i];
            C3D_TexEnvSrc(&e,C3D_RGB,src[s.a],src[s.b],src[s.c]);
            C3D_TexEnvOpRgb(&e,channel[s.channel],channel[0],channel[0]);
            C3D_TexEnvFunc(&e,C3D_RGB,func[s.op]);
            C3D_TexEnvScale(&e,C3D_RGB,s.scale==2?GPU_TEVSCALE_2:GPU_TEVSCALE_1);
            C3D_TexEnvColor(&e,C2D_Color32(s.k[0],s.k[1],s.k[2],255));
            C3D_TexEnvSrc(&e,C3D_Alpha,GPU_PRIMARY_COLOR,GPU_PRIMARY_COLOR,GPU_PRIMARY_COLOR);
        }
        if(!diff||!l->cached||memcmp(&e,l->last+i,sizeof e)){
            C3D_SetTexEnv(i,&e);l->last[i]=e;tm->updates++;
        }
    }
    l->cached=true;
}
static bool begin(Lab *l)
{
    if(R_FAILED(GSPGPU_FlushDataCache(l->read,S*S*4))||!C3D_FrameBegin(0))return false;
    l->cached=false;
    C3D_BindProgram(&l->program);
    C3D_AttrInfo *a=C3D_GetAttrInfo();AttrInfo_Init(a);
    for(unsigned i=0;i<5;i++)AttrInfo_AddLoader(a,i,GPU_FLOAT,(i==0||i==4)?4:2);
    C3D_BufInfo *b=C3D_GetBufInfo();BufInfo_Init(b);
    BufInfo_Add(b,l->v,sizeof(Vertex),5,0x43210);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false,GPU_ALWAYS,GPU_WRITE_COLOR);
    C3D_AlphaTest(false,GPU_ALWAYS,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,GPU_ZERO,GPU_ONE,GPU_ZERO);
    return true;
}
static FilmStatus tile(Lab *l,const PPlan *plan,const PTable *table,const FilmRgb *src,uint8_t *out,PTime *tm)
{
    PMode m=plan->mode;
    uint64_t start=tick(),t=start;
    unsigned n=pack(l,m,table,src);
    tm->pack+=tick()-t;t=tick();
    if(m<CUBE17)C3D_TexFlush(l->tex);
    if(m==GRAIN3||m==GRAIN_SPLIT){C3D_TexFlush(l->tex+1);C3D_TexFlush(l->tex+2);}
    if(R_FAILED(GSPGPU_FlushDataCache(l->v,(n+18)*sizeof(Vertex))))return FILM_DEVICE;
    tm->flush+=tick()-t;
    for(unsigned j=0;j<plan->passes;j++){
        bool intermediate=j+1<plan->passes && m!=ROUNDTRIP;
        t=tick();
        if((!j||m==ROUNDTRIP)&&!begin(l))return FILM_DEVICE;
        tm->wait+=tick()-t;t=tick();
        C3D_RenderTarget *target=intermediate?l->scratch:l->dest;
        C3D_RenderTargetClear(target,C3D_CLEAR_COLOR,0,0);
        if(!C3D_FrameDrawOn(target)){C3D_FrameEnd(0);return FILM_DEVICE;}
        const PPass *pass=plan->pass+j;
        for(unsigned k=0;k<3;k++){
            unsigned ix=m>=CUBE17?3:j&&k==0&&m!=ROUNDTRIP?4:k;
            if(pass->units&(1u<<k))C3D_TexBind(k,l->tex+ix);
        }
        unsigned batch=(m==BATCH||m==DIRTY)?24:1;
        for(unsigned k=0;k<batch;k++){
            configure(l,pass,m==DIRTY,tm);
            C3D_DrawArrays(GPU_TRIANGLES,k*6,batch>1?6:n);tm->draws++;
        }
        if(intermediate){
            C3D_FrameSplit(0);tm->submit+=tick()-t;continue;
        }
        PPass marker={.count=1,.ops={{.op=REP,.a=VERT,.b=VERT,.c=VERT,.scale=1}}};
        configure(l,&marker,false,tm);C3D_DrawArrays(GPU_TRIANGLES,n,18);
        tm->submit+=tick()-t;t=tick();
        C3D_SyncDisplayTransfer(target->frameBuf.colorBuf,GX_BUFFER_DIM(S,S),(u32*)l->read,GX_BUFFER_DIM(S,S),
            GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8)|GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
        tm->transfer+=tick()-t;tm->reads++;t=tick();
        C3D_FrameEnd(0);
        if(!C3D_FrameBegin(0))return FILM_DEVICE;
        C3D_FrameEnd(GX_CMDLIST_FLUSH);
        if(R_FAILED(GSPGPU_InvalidateDataCache(l->read,S*S*4)))return FILM_DEVICE;
        tm->wait+=tick()-t;t=tick();
        FilmGpuReadbackAxes axes;
        if(!film_gpu_readback_axes(l->read,S,&axes))return FILM_CORRUPT;
        for(unsigned i=0;i<PN;i++){
            const uint8_t *p=film_gpu_readback_pixel(l->read,S,i%PW,i/PW,axes);
            out[3*i]=p[3];out[3*i+1]=p[2];out[3*i+2]=p[1];
            if(j+1<plan->passes)store(l->tex,i%PW,i/PW,p[3],p[2],p[1]);
        }
        tm->layout+=tick()-t;
        if(j+1<plan->passes){t=tick();C3D_TexFlush(l->tex);tm->flush+=tick()-t;}
    }
    tm->wall+=tick()-start;
    return FILM_OK;
}
/* The sample stream is tile-major, then exact/table/device RGB24. */
typedef struct {FilmRgb src[PN];uint8_t rgb[3][3*PN];} Work;
FilmStatus p_device(const char *source,const char *dir,const FilmRawScene *scene,const FilmLut *lut,
                    void (*restore_units)(void),bool (*progress)(const char *,unsigned,unsigned))
{
    if(!source||strcmp(source,"film-pica-suite/v1")||!film_runtime_source_valid(source))return FILM_STATE;
    if(!restore_units||!progress)return FILM_INVALID;
    char path[192];
    snprintf(path,sizeof path,"%s/pica.csv",dir);
    FILE *f=fopen(path,"w");
    if(!f)return FILM_IO;
    bool io=fputs("mode,input,rep,status,tiles,init,bake,upload,exact,fast,wall,pack,flush,submit,transfer,wait,layout,draws,updates,reads,linear,vram,work,hash0,hash1,hash2\n",f)>=0;
    unsigned linear=linearSpaceFree(),vram=vramSpaceFree();
    Lab lab={0};
    Work *w=malloc(sizeof *w);
    uint64_t start=tick();
    bool gpu=init(&lab);
    uint64_t setup=us(tick()-start);
    unsigned dl=linear-linearSpaceFree(),dv=vram-vramSpaceFree();
    FilmRawScene half={0},small={0};
    bool full=scene&&scene->pixels&&scene->width==640&&scene->height==480;
    bool preview=full&&film_raw_scene_preview_half(scene,&half)==FILM_OK&&
        film_raw_scene_preview_half(&half,&small)==FILM_OK&&small.width==PW&&small.height==PH;
    film_raw_scene_free(&half);
    bool stop=false,failed=false;
    unsigned done=0;
    for(PMode m=COPY;m<PCOUNT&&!stop;m++){
        PPlan plan={0};
        PTable table={0};
        start=tick();
        FilmStatus base=p_compile(source,m,&plan);
        if(base==FILM_OK)base=p_table(source,m,lut,&table);
        uint64_t bake=us(tick()-start);
        start=tick();
        unsigned needed=m>=CUBE17?8:m==GRAIN3||m==GRAIN_SPLIT?7:m>=RAW_GAIN?3:1;
        bool available=gpu&&(lab.allocated&needed)==needed&&(m<RAW_GAIN||lab.large)&&
            ((m!=RESIDENT&&m!=GRAIN_SPLIT)||lab.scratch);
        if(base==FILM_OK&&available)upload_table(&lab,m,&table);
        uint64_t upload=us(tick()-start);
        for(unsigned q=0;q<3&&!stop;q++)for(unsigned rep=0;rep<3&&!stop;rep++){
            const char *kind=((const char*[]){"stress","preview","full"})[q];
            if(!progress(p_names[m],done,PCOUNT*9)){stop=true;break;}
            FilmStatus s=base;
            if(!w)s=FILM_NOMEM;
            if((q==1&&!preview)||(q==2&&!full))s=FILM_INVALID;
            unsigned count=q==2?16:1,tiles=0;
            uint32_t hash[3]={1,1,1};
            uint64_t cpu[2]={0};
            PTime tm={0};
            FILE *sample=NULL;
            if(!rep&&s==FILM_OK){
                snprintf(path,sizeof path,"%s/%s_%s.rgb",dir,p_names[m],kind);
                sample=fopen(path,"wb");
                if(!sample)io=false;
            }
            FilmStatus device=available?FILM_OK:FILM_DEVICE;
            for(unsigned i=0;i<count&&s==FILM_OK;i++){
                if(!progress(NULL,0,0)){stop=true;s=FILM_STATE;break;}
                p_input(q==2?scene:q?&small:NULL,i%4,i/4,w->src);
                for(unsigned j=0;j<3;j++){
                    unsigned k=(j+rep)%3;
                    if(k==2){
                        if(device==FILM_OK){
                            device=tile(&lab,&plan,&table,w->src,w->rgb[2],&tm);
                            if(device==FILM_CORRUPT&&!rep&&!q){
                                snprintf(path,sizeof path,"%s/%s_fault.abgr",dir,p_names[m]);
                                FILE *dump=fopen(path,"wb");
                                if(!dump)io=false;
                                else{
                                    if(fwrite(lab.read,4,S*S,dump)!=S*S)io=false;
                                    if(fclose(dump))io=false;
                                }
                            }
                        }
                    }else if(!k||m>=RAW_GAIN){
                        start=tick();
                        p_reference(m,&table,w->src,w->rgb[k],k!=0);
                        cpu[k]+=tick()-start;
                    }
                }
                if(m<RAW_GAIN){cpu[1]=cpu[0];memcpy(w->rgb[1],w->rgb[0],PN*3);}
                for(unsigned k=0;k<(device==FILM_OK?3u:2u);k++){
                    for(unsigned h=0;h<PN*3;h++)hash[k]=hash[k]*33u+w->rgb[k][h];
                    if(sample&&fwrite(w->rgb[k],1,PN*3,sample)!=PN*3)io=false;
                }
                tiles++;
            }
            if(sample&&fclose(sample))io=false;
            if(s==FILM_OK)s=device;
            if(s!=FILM_OK)failed=true;
            if(fprintf(f,"%s,%s,%u,%d,%u",p_names[m],kind,rep,s,tiles)<0)io=false;
            uint64_t times[]={setup,bake,upload,us(cpu[0]),us(cpu[1]),us(tm.wall),us(tm.pack),
                us(tm.flush),us(tm.submit),us(tm.transfer),us(tm.wait),us(tm.layout)};
            for(unsigned j=0;j<12;j++)if(fprintf(f,",%" PRIu64,times[j])<0)io=false;
            if(fprintf(f,",%u,%u,%u,%u,%u,%u,%" PRIu32 ",%" PRIu32 ",%" PRIu32 "\n",
                tm.draws,tm.updates,tm.reads,dl,dv,(unsigned)(sizeof *w+sizeof lab+sizeof table+
                table.side*table.side*table.side*sizeof(FilmRgb)),hash[0],hash[1],hash[2])<0||fflush(f))io=false;
            done++;
        }
        free(table.cube);
    }
    release(&lab,restore_units);free(w);film_raw_scene_free(&small);
    if(fclose(f))io=false;
    return !io?FILM_IO:stop?FILM_STATE:failed?FILM_DEVICE:FILM_OK;
}
#endif
