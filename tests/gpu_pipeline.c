#include "gpu_cost.h"
#include "film_runtime_contract.h"
#include "film.h"
#include "darkroom.h"
#include "raw_darkroom.h"
#include "layered_grain.h"
#include "gpu_layout.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void bad_pixels(void)
{
    uint16_t raw[12*12],before[12*12];
    for(unsigned y=0;y<12;++y)for(unsigned x=0;x<12;++x)raw[y*12+x]=100+100*((y&1)*2+(x&1));
    raw[4*12+4]=1023;raw[7*12+7]=0;raw[0]=1023;
    memcpy(before,raw,sizeof raw);
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK);
    assert(raw[4*12+4]==100&&raw[7*12+7]==400&&raw[0]==1023);
    for(unsigned y=0;y<12;++y)for(unsigned x=0;x<12;++x)raw[y*12+x]=x<6?100:800;
    memcpy(before,raw,sizeof raw);assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK);
    assert(!memcmp(before,raw,sizeof raw)); /* Coherent edge is not a defect. */
    for (unsigned i = 0; i < 144; ++i) before[i] = 96;
    memcpy(raw, before, sizeof raw);
    raw[3*12+3] = raw[3*12+5] = raw[5*12+3] = 900; /* Three nearby B sites. */
    raw[8*12+9] = 0; /* A weak green dropout that used to render magenta. */
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK);
    assert(!memcmp(before,raw,sizeof raw));

    for (unsigned y = 0; y < 12; ++y) for (unsigned x = 0; x < 12; ++x)
        before[y*12+x] = x < 8 ? 54 : 320;
    memcpy(raw, before, sizeof raw);
    raw[0*12+3] = raw[2*12+5] = raw[4*12+5] = 0; /* Same-phase chain reaching the border. */
    raw[6*12+10] = raw[8*12+10] = 0;
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK);
    assert(!memcmp(before,raw,sizeof raw));

    for (unsigned y = 0; y < 12; ++y) for (unsigned x = 0; x < 12; ++x)
        raw[y*12+x] = x < 6 ? 0 : 96; /* Genuine black region and its edge. */
    memcpy(before, raw, sizeof raw);
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK);
    assert(!memcmp(before,raw,sizeof raw));

    for (unsigned i = 0; i < 144; ++i) raw[i] = 96;
    for (unsigned x = 0; x < 12; ++x) raw[4*12+x] = 900; /* Thin scene detail. */
    raw[8*12+8] = raw[8*12+9] = raw[9*12+8] = raw[9*12+9] = 800; /* Detail in all phases. */
    memcpy(before, raw, sizeof raw);
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK&&!memcmp(before,raw,sizeof raw));

    /* ROLL0138: both green sites alongside a small highlight must survive cleanup. */
    static const uint16_t highlight[7][7] = {
        {103, 87,  92,  78,  88, 80,  97},
        { 87, 95,  90,  91,  90, 89,  86},
        { 99, 94, 159, 188, 160, 94, 113},
        { 91,108, 186, 357, 197, 93,  94},
        {104, 99, 143, 138, 144, 99, 107},
        { 90, 90,  94,  92,  84, 78,  93},
        { 99, 93, 113,  90, 109, 85, 101},
    };
    for (unsigned i = 0; i < 144; ++i) raw[i] = 90;
    for (unsigned y = 0; y < 7; ++y) memcpy(raw + (y+2)*12+2, highlight[y], sizeof highlight[y]);
    memcpy(before, raw, sizeof raw);
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK);
    assert(!memcmp(before,raw,sizeof raw));
    FilmRaw10View view = {12,12,raw};
    FilmRawIsp isp = film_raw_isp_default();
    FilmRawScene scene = {0};
    assert(film_raw_scene_prepare(&view,&isp,&scene)==FILM_OK);
    FilmRgb center = scene.pixels[5*12+5];
    assert(fabsf(center.b-357.f/1023.f)<1e-6f);
    assert(center.g >= 138.f/1023.f && center.g <= 197.f/1023.f);
    film_raw_scene_free(&scene);

    for (unsigned i = 0; i < 144; ++i) raw[i] = 320;
    raw[4*12+4] = raw[4*12+6] = raw[6*12+4] = raw[6*12+6] = 1023; /* Ambiguous larger cluster. */
    raw[8*12+9] = 224; /* Regular threshold still applies outside dark flat areas. */
    memcpy(before, raw, sizeof raw);
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_OK&&!memcmp(before,raw,sizeof raw));
    raw[3]=1024;memcpy(before,raw,sizeof raw);
    assert(film_raw_bad_pixel_clean(raw,12,12)==FILM_CORRUPT&&!memcmp(before,raw,sizeof raw));
    puts("PASS hot/dead, exact-zero dropouts and small same-CFA cluster correction; black and detail preserved");
}
static void layout(void)
{
    unsigned sizes[][2]={{8,8},{256,256},{1024,512}};
    for(unsigned n=0;n<3;++n){unsigned w=sizes[n][0],h=sizes[n][1];
        uint8_t *seen=calloc((size_t)w*h,1);assert(seen);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            unsigned offset=film_gpu_texel_offset(x,y,w,h);assert(!(offset&3)&&offset<(size_t)w*h*4);
            assert(!seen[offset/4]);seen[offset/4]=1;
        }
        for(unsigned i=0;i<w*h;++i)assert(seen[i]);free(seen);
        assert(film_gpu_texel_offset(0,0,w,h)==0&&film_gpu_texel_offset(1,0,w,h)==4);
        assert(film_gpu_texel_offset(0,1,w,h)==8);
    }
    /* Independent decoder of PICA tile row and Morton Y for the exact
     * 480-in-512 source and the 254-in-256 tile from device run 4321709043998. */
    for(unsigned h=256;h<=512;h*=2){
        unsigned w=h==256?256:1024;
        for(unsigned y=0;y<(h==256?254:480);y++){
            unsigned t=film_gpu_texel_offset(253,y,w,h)/4;
            assert((t/64/(w/8))*8+((t>>1)&1)+((t>>2)&2)+((t>>3)&4)==y);
        }
    }
    puts("PASS rectangular texture layout bijection, corners and 8px tile boundaries");
}
static unsigned quant(float v){return (unsigned)lroundf(fminf(fmaxf(v,0),255));}
static unsigned compose(unsigned photo,const uint8_t m[5])
{
    unsigned gain=128;
    for(unsigned layer=0;layer<3;++layer)gain=quant(2.f*gain*m[layer]/255);
    unsigned v=quant(2.f*photo*gain/255);v=quant(v+(photo?m[3]:0));return v>m[4]?v-m[4]:0;
}
static unsigned grain_calls;
static FilmStatus counted(FilmImage *image,const FilmLayeredGrain *p,
    const FilmGrainProfile *profile,const FilmGrainTexture *texture)
{++grain_calls;return film_grain_layered_texture(image,p,profile,texture);}
static void grain_and_pair(void)
{
    FilmGrainProfile profile;FILE *file=fopen("romfs/grain/medium.f3g","rb");
    assert(file&&film_grain_profile_load(file,&profile)==FILM_OK);fclose(file);
    FilmFrame frame={.recipe=film_default_recipe()};assert(film_image_alloc(&frame.source,510,258,FILM_RGB24)==FILM_OK);
    size_t count=(size_t)frame.source.width*frame.source.height;
    for(unsigned y=0;y<258;++y)for(unsigned x=0;x<510;++x){unsigned i=(y*510+x)*3;
        frame.source.pixels[i]=frame.source.pixels[i+1]=frame.source.pixels[i+2]=(uint8_t)(x%256);}
    FilmGrainGpuWorkspace packed={0};
    assert(film_grain_gpu_workspace_reserve(&packed,0)==FILM_OK&&!packed.planes);
    assert(film_grain_gpu_workspace_reserve(&packed,16)==FILM_OK&&packed.capacity==16);
    assert(film_grain_gpu_workspace_reserve(&packed,count)==FILM_OK&&packed.capacity==count);
    float *planes=packed.planes,*sigma=packed.sigma;
    uint8_t *tone=packed.response_code;
    assert(film_grain_gpu_workspace_reserve(&packed,count/2)==FILM_OK&&packed.planes==planes);
    assert(film_grain_gpu_workspace_reserve(&packed,SIZE_MAX)==FILM_INVALID&&packed.planes==planes);
    memset(packed.zero_mask,0x5a,count);
    float *again=malloc(count*3*sizeof(float)),*second=malloc(count*sizeof(float));
    uint8_t *tone2=malloc(count);assert(again&&second&&tone2);
    FilmLayeredGrain p={.amount=.5f,.size=1,.coarse=.5f,.shadow=.8f,.mid=1.1f,.highlight=.7f,.reference_width=510,.seed=1234};
    uint8_t m[5]={9,9,9,9,9},before[5];memcpy(before,m,5);

    float huge[3]={1000,0,0};assert(film_grain_gpu_masks(huge,.7f,0,m)==FILM_UNSUPPORTED&&!memcmp(m,before,5));
    unsigned maximum=0,peak_input=0,peak_actual=0,peak_expected=0;
    for(unsigned kind=0;kind<3;++kind){p.coarse=kind==0?.2f:kind==1?.5f:.8f;
        assert(film_grain_response_prepare(&frame.source,&p,&profile,NULL,planes,sigma,tone)==FILM_OK);
        assert(film_grain_response_prepare(&frame.source,&p,&profile,NULL,again,second,tone2)==FILM_OK);
        uint8_t row[254][5];

        assert(film_grain_gpu_mask_row(planes,sigma,tone,255,row)==FILM_INVALID);
        assert(film_grain_gpu_mask_row(planes,sigma,tone,254,row)==FILM_OK);
        for(unsigned x=0;x<254;x++){
            uint8_t single[5];
            assert(film_grain_gpu_masks(planes+3*x,sigma[x],tone[x],single)==FILM_OK);
            assert(!memcmp(row[x],single,5));
        }
        assert(!memcmp(planes,again,count*3*sizeof(float))&&!memcmp(sigma,second,count*sizeof(float)));
        assert(!memcmp(tone,tone2,count));
        for(size_t i=0;i<count;++i)assert(packed.zero_mask[i]==0x5a);
        FilmImage reference={0};assert(film_image_alloc(&reference,510,258,FILM_RGB24)==FILM_OK);memcpy(reference.pixels,frame.source.pixels,count*3);
        assert(film_grain_layered_texture(&reference,&p,&profile,NULL)==FILM_OK);
        for(unsigned y0=0;y0<258;y0+=254)for(unsigned x0=0;x0<510;x0+=254)
            for(unsigned y=y0;y<258&&y<y0+254;++y)for(unsigned x=x0;x<510&&x<x0+254;++x){
                size_t i=(size_t)y*510+x;uint8_t a[5],b[5];
                assert(film_grain_gpu_masks(planes+3*i,sigma[i],tone[i],a)==FILM_OK);
                assert(film_grain_gpu_masks(again+3*i,second[i],tone2[i],b)==FILM_OK&&!memcmp(a,b,5));
                unsigned actual=compose(frame.source.pixels[3*i],a),expected=reference.pixels[3*i];
                unsigned error=actual>expected?actual-expected:expected-actual;if(error>maximum){maximum=error;peak_input=frame.source.pixels[3*i];peak_actual=actual;peak_expected=expected;}
            }
        film_image_free(&reference);
    }
    fprintf(stderr,"affine max=%u input=%u actual=%u CPU=%u\n",maximum,peak_input,peak_actual,peak_expected);
    assert(maximum<=8); /* Explicit RGBA8 affine approximation, not CPU bit identity. */
    for(unsigned y=0;y<258;++y)for(unsigned x=0;x<510;++x){size_t i=((size_t)y*510+x)*3;
        frame.source.pixels[i]=x%256;frame.source.pixels[i+1]=255-x%256;frame.source.pixels[i+2]=y%256;}
    p.coarse=.5f;
    assert(film_grain_response_prepare(&frame.source,&p,&profile,NULL,planes,sigma,tone)==FILM_OK);
    FilmImage color={0};assert(film_image_alloc(&color,510,258,FILM_RGB24)==FILM_OK);memcpy(color.pixels,frame.source.pixels,count*3);
    assert(film_grain_layered_texture(&color,&p,&profile,NULL)==FILM_OK);
    unsigned color_max=0;
    for(size_t i=0;i<count;++i){assert(film_grain_gpu_masks(planes+3*i,sigma[i],tone[i],m)==FILM_OK);
        for(unsigned c=0;c<3;++c){unsigned actual=compose(frame.source.pixels[3*i+c],m),expected=color.pixels[3*i+c];
            unsigned error=actual>expected?actual-expected:expected-actual;if(error>color_max)color_max=error;}}
    fprintf(stderr,"color affine max=%u\n",color_max);assert(color_max<=8);film_image_free(&color);

    p.seed++;assert(film_grain_response_prepare(&frame.source,&p,&profile,NULL,again,second,tone2)==FILM_OK);
    assert(memcmp(planes,again,count*3*sizeof(float)));
    p.size=2;assert(film_grain_response_prepare(&frame.source,&p,&profile,NULL,again,second,tone2)==FILM_OK);
    assert(memcmp(planes,again,count*3*sizeof(float)));
    film_grain_gpu_workspace_free(&packed);
    assert(!packed.capacity&&!packed.planes&&!packed.sigma&&!packed.response_code&&!packed.zero_mask);
    film_grain_gpu_workspace_free(&packed);
    free(again);free(second);free(tone2);
    frame.recipe.grain_amount=.5f;frame.recipe.crop_percent=50;frame.recipe.scale=FILM_150;
    FilmDevelopOptions options={.layered_grain=true,.grain=FILM_GRAIN_MEDIUM,.grain_size=1,.grain_shadow=.8f,.grain_mid=1.1f,.grain_highlight=.7f,
        .grain_profile=&profile,.grain_renderer=counted};
    FilmDarkroom room={0};grain_calls=0;
    assert(film_darkroom_preview(&room,&frame,NULL,&options)==FILM_OK&&grain_calls==1);
    FilmRect crop;assert(film_composition_rect(510,258,&frame.recipe,&crop)==FILM_OK);
    FilmImage inset={0};assert(film_resize(&room.preview,crop.width,crop.height,FILM_BILINEAR,&inset)==FILM_OK);
    for(unsigned y=0;y<crop.height;++y)assert(!memcmp(inset.pixels+(size_t)y*crop.width*3,
        room.composition_view.pixels+((size_t)(crop.y+y)*510+crop.x)*3,(size_t)crop.width*3));
    const char *expected="build/gpu-pair-expected.jpg",*saved="build/gpu-pair-saved.jpg";unlink(expected);unlink(saved);
    assert(film_jpeg_write_darkroom(expected,&room.preview)==FILM_OK);
    assert(film_darkroom_finish(&room,true,saved)==FILM_OK&&grain_calls==1);
    FILE *a=fopen(expected,"rb"),*b=fopen(saved,"rb");assert(a&&b);int x,y;
    do{x=fgetc(a);y=fgetc(b);assert(x==y);}while(x!=EOF);fclose(a);fclose(b);unlink(saved);
    assert(film_darkroom_render_output(&room,&frame,NULL,NULL,&options)==FILM_OK);
    assert(grain_calls==2&&!room.composition_view.pixels&&!room.canvas.pixels);
    assert(film_darkroom_finish(&room,true,saved)==FILM_OK&&grain_calls==2);
    a=fopen(expected,"rb");b=fopen(saved,"rb");assert(a&&b);
    do{x=fgetc(a);y=fgetc(b);assert(x==y);}while(x!=EOF);fclose(a);fclose(b);unlink(expected);unlink(saved);
    film_image_free(&inset);film_frame_free(&frame);
    puts("PASS packed GPU response workspace growth/reuse with exact mask/planes and disjoint layout");
    printf("PASS deterministic 3-scale masks, 254px boundaries, seed/size changes, single grain pass, composition/output and JPEG identity; software affine max error=%u/255\n",maximum);
}
static void grain_budget(void)
{
    enum { W=128,H=128,N=W*H };
    FilmImage input={0},old={0},balanced={0};
    assert(film_image_alloc(&input,W,H,FILM_RGB24)==FILM_OK);
    assert(film_image_alloc(&old,W,H,FILM_RGB24)==FILM_OK);
    assert(film_image_alloc(&balanced,W,H,FILM_RGB24)==FILM_OK);
    float *planes=malloc(N*3*sizeof *planes),*sigma=malloc(N*sizeof *sigma);
    uint8_t *tone=malloc(N);
    assert(planes&&sigma&&tone);
    FilmGrainProfile profile={0};
    for(unsigned i=0;i<9;++i){profile.code[i]=i*31.875f;profile.rms[i]=12;}
    FilmLayeredGrain p={.amount=.8f,.size=1,.coarse=.5f,.shadow=1,.mid=1,.highlight=1,
        .reference_width=W,.seed=1234};
    uint32_t rng=UINT32_C(16284637);
    for(unsigned level=0;level<=2;++level){
        for(unsigned i=0;i<N;++i){
            rng=rng*UINT32_C(1664525)+UINT32_C(1013904223);
            int residual=(int)((rng>>16)%15)-7;
            int v=128+(int)level*residual;
            memset(input.pixels+3*i,v,3);
        }
        memcpy(old.pixels,input.pixels,3*N);memcpy(balanced.pixels,input.pixels,3*N);
        p.noise_budget=false;
        assert(film_grain_layered(&old,&p,&profile)==FILM_OK);
        p.noise_budget=true;
        assert(film_grain_layered(&balanced,&p,&profile)==FILM_OK);
        assert(film_grain_response_prepare(&input,&p,&profile,NULL,planes,sigma,tone)==FILM_OK);
        float before=0,after=0,mean_delta=0;
        unsigned error=0;
        for(unsigned i=0;i<N;++i){
            int a=(int)old.pixels[3*i]-128,b=(int)balanced.pixels[3*i]-128;
            before+=a*a;after+=b*b;mean_delta+=b-(input.pixels[3*i]-128);
            uint8_t mask[5];
            assert(film_grain_gpu_masks(planes+3*i,sigma[i],tone[i],mask)==FILM_OK);
            int diff=abs((int)compose(input.pixels[3*i],mask)-balanced.pixels[3*i]);
            if((unsigned)diff>error)error=(unsigned)diff;
        }
        assert(error<=5 && fabsf(mean_delta/N)<1.2f);
        if(level==0)assert(!memcmp(old.pixels,balanced.pixels,3*N));
        else assert(after<(level==1?.97f:.91f)*before);
        printf("Noise budget level %u: total RMS %.3f -> %.3f; software GPU max diff=%u/255\n",
            level,sqrtf(before/N),sqrtf(after/N),error);
    }
    free(planes);free(sigma);free(tone);
    film_image_free(&input);film_image_free(&old);film_image_free(&balanced);
}
static void scale_energy_and_exposure(void)
{
    enum {W=128,H=128,N=W*H};
    FilmGrainProfile profile={0};
    FILE *f=fopen("romfs/grain/medium.f3g","rb");assert(f);
    assert(film_grain_profile_load(f,&profile)==FILM_OK);fclose(f);
    FilmImage flat={0};
    assert(film_image_alloc(&flat,W,H,FILM_RGB24)==FILM_OK);
    memset(flat.pixels,128,3*N);
    float *planes=malloc(N*3*sizeof *planes),*sigma=malloc(N*sizeof *sigma);
    uint8_t *tone=malloc(N);
    assert(planes&&sigma&&tone);
    FilmLayeredGrain p={.amount=.8f,.size=1,.coarse=.5f,.shadow=1,.mid=1,.highlight=1,
        .reference_width=W,.seed=765321};
    assert(film_grain_response_prepare(&flat,&p,&profile,NULL,planes,sigma,tone)==FILM_OK);
    double corr[3]={0};
    for(unsigned b=0;b<3;++b){
        double aa=0,bb=0,ab=0;
        for(unsigned y=0;y<H;++y)for(unsigned x=1;x<W;++x){
            float u=planes[3*(y*W+x-1)+b],v=planes[3*(y*W+x)+b];
            aa+=u*u;bb+=v*v;ab+=u*v;
        }
        assert(aa/N>.001 && aa/N<1.5);
        corr[b]=ab/sqrt(aa*bb);
    }
    assert(corr[1]>corr[0]+.2 && corr[2]>corr[1]+.12);
    printf("Existing grain planes, lag-1 correlations: %.4f %.4f %.4f\n",corr[0],corr[1],corr[2]);
    free(planes);free(sigma);free(tone);film_image_free(&flat);

    FilmRgb *rgb=malloc(N*sizeof *rgb);assert(rgb);
    for(unsigned i=0;i<N;++i)rgb[i]=(FilmRgb){.12f,.12f,.12f};
    FilmRawScene scene={W,H,rgb};
    FilmRecipe recipe=film_default_recipe(),clean=recipe;
    clean.aspect=recipe.aspect=FILM_1_1;
    recipe.grain_amount=.8f;recipe.grain_seed=p.seed;
    FilmDevelopOptions o={.layered_grain=true,.grain=FILM_GRAIN_MEDIUM,.grain_size=1,
        .grain_shadow=1,.grain_mid=1,.grain_highlight=1,.grain_profile=&profile,
        .grain_renderer=film_grain_layered_texture};
    double rms[3]={0};
    for(int ev=-3;ev<=3;ev+=3){
        FilmDevelopCanvas canvas={0};FilmImage textured={0},reference={0};
        recipe.input_tone.value[FILM_TONE_EV]=ev;
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&canvas)==FILM_OK);
        assert(film_develop_canvas_render(&canvas,&recipe,&o,false,&textured)==FILM_OK);
        assert(film_develop_canvas_render(&canvas,&clean,&o,false,&reference)==FILM_OK);
        assert(textured.width==W&&textured.height==H&&reference.width==W&&reference.height==H);
        double sum=0;
        for(unsigned i=0;i<N;++i){
            int d=(int)textured.pixels[3*i]-reference.pixels[3*i];
            sum+=d*d;
        }
        rms[(ev+3)/3]=sqrt(sum/N);
        film_image_free(&textured);film_image_free(&reference);film_develop_canvas_free(&canvas);
    }
    printf("Existing grain response at -3/0/+3 EV RMS: %.3f %.3f %.3f\n",rms[0],rms[1],rms[2]);
    assert(rms[1]>1.3*rms[0] && rms[1]>2*rms[2] && rms[0]>1);
    free(rgb);
}

static void sharpen_before_grain(void)
{
    enum {W=128,H=128,N=W*H};
    FilmDevelopCanvas canvas={W,H,malloc(N*3*sizeof(uint16_t))};
    assert(canvas.pixels);
    uint32_t rng=UINT32_C(9897721);
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        rng=rng*UINT32_C(1664525)+UINT32_C(1013904223);
        int value=(x<W/2?100:160)+(int)((rng>>16)%21)-10;
        for(unsigned c=0;c<3;++c)canvas.pixels[3*(y*W+x)+c]=257*value;
    }
    FilmRecipe recipe=film_default_recipe();recipe.sharpness=5;recipe.aspect=FILM_1_1;
    FilmImage a={0},b={0};
    FilmDevelopOptions guard={.grain_noise_budget=true};
    assert(film_develop_canvas_render(&canvas,&recipe,NULL,false,&a)==FILM_OK);
    assert(film_develop_canvas_render(&canvas,&recipe,&guard,false,&b)==FILM_OK);
    double ordinary=0,protected=0,edge_diff=0;
    unsigned n=0;
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        unsigned i=(y*W+x)*3;
        if(x==W/2-1||x==W/2){edge_diff+=abs((int)a.pixels[i]-b.pixels[i]);continue;}
        int base=x<W/2?100:160;
        int u=(int)a.pixels[i]-base,v=(int)b.pixels[i]-base;
        ordinary+=u*u;protected+=v*v;++n;
    }
    printf("Sharp +5 flat-patch RMS %.3f -> %.3f; edge response difference %.3f codes\n",
           sqrt(ordinary/n),sqrt(protected/n),edge_diff/(2*H));
    assert(protected<ordinary*.93 && edge_diff/(2*H)<2);
    film_image_free(&a);film_image_free(&b);
    recipe.sharpness=-5;
    assert(film_develop_canvas_render(&canvas,&recipe,NULL,false,&a)==FILM_OK);
    assert(film_develop_canvas_render(&canvas,&recipe,&guard,false,&b)==FILM_OK);
    assert(!memcmp(a.pixels,b.pixels,N*3));
    film_image_free(&a);film_image_free(&b);film_develop_canvas_free(&canvas);
}
int main(void)
{
    uint64_t us[3][2]={{3000,1000},{90000,1000},{4000,2000}};
    double ratio,saved;
    assert(film_cost_summary(us,&ratio,&saved)&&ratio==3&&saved==2);
    us[0][1]=5000;us[1][1]=100000;
    assert(film_cost_summary(us,&ratio,&saved)&&ratio<1&&saved==-2);
    us[1][1]=0;
    assert(!film_cost_summary(us,&ratio,&saved));
    bad_pixels();layout();grain_and_pair();grain_budget();scale_energy_and_exposure();sharpen_before_grain();return 0;
}
