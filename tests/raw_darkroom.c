#include "raw_darkroom.h"
#include "color_encoding.h"
#include "darkroom.h"
#include "layered_grain.h"
#include "film_runtime_contract.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void half_scene_preview(void)
{
    FilmRgb input[7*5];
    for(unsigned y=0;y<5;++y)for(unsigned x=0;x<7;++x)
        input[y*7+x]=(FilmRgb){x+10.f*y,x-y/10.f,(float)(x+y)};
    FilmRgb unchanged[35];memcpy(unchanged,input,sizeof input);
    FilmRawScene src={7,5,input},half={0};
    assert(film_raw_scene_preview_half(&src,&half)==FILM_OK);
    assert(half.width==4&&half.height==3);
    for(unsigned y=0;y<half.height;++y)for(unsigned x=0;x<half.width;++x){
        float r=0,g=0,b=0;unsigned n=0;
        for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx){
            unsigned xx=x*2+dx,yy=y*2+dy;
            if(xx>=7||yy>=5)continue;
            FilmRgb v=input[yy*7+xx];r+=v.r;g+=v.g;b+=v.b;++n;
        }
        FilmRgb v=half.pixels[y*half.width+x];
        assert(fabsf(v.r-r/n)<1e-6f&&fabsf(v.g-g/n)<1e-6f&&fabsf(v.b-b/n)<1e-6f);
    }
    assert(!memcmp(unchanged,input,sizeof input));
    assert(film_raw_scene_preview_half(&src,&half)==FILM_INVALID);
    assert(film_raw_scene_preview_half(&src,&src)==FILM_INVALID);
    film_raw_scene_free(&half);
}
static float encoded(float x) {return x<=.0031308f?12.92f*x:1.055f*powf(x,1/2.4f)-.055f;}
static unsigned cfa_color(unsigned cfa,unsigned phase)
{ static const unsigned table[4][4]={{0,1,1,2},{2,1,1,0},{1,0,2,1},{1,2,0,1}};return table[cfa][phase]; }
static void unpack(void)
{
    uint8_t wire[2048];uint16_t samples[1024];
    for(unsigned i=0;i<1024;++i){wire[2*i]=i>>2;wire[2*i+1]=i&3;samples[i]=999;}
    assert(film_raw10_unpack(wire,sizeof wire,32,32,samples,1024)==FILM_OK);
    for(unsigned i=0;i<1024;++i)assert(samples[i]==i);
    for(unsigned i=0;i<1024;++i)samples[i]=999;
    wire[2047]=4;
    assert(film_raw10_unpack(wire,sizeof wire,32,32,samples,1024)==FILM_CORRUPT);
    for(unsigned i=0;i<1024;++i)assert(samples[i]==999);
    assert(film_raw10_unpack(wire,sizeof wire-1,32,32,samples,1024)==FILM_INVALID);
    assert(film_raw10_unpack(wire,sizeof wire,31,32,samples,1024)==FILM_INVALID);
    assert(film_raw10_unpack(wire,sizeof wire,32,32,(uint16_t *)wire,1024)==FILM_INVALID);
}
static void phase_levels(void)
{
    uint16_t raw[192];
    FilmRaw10View view={16,12,raw};
    FilmRawIsp p=film_raw_isp_default();
    p.white=1000;
    for(unsigned k=0;k<4;k++)p.black[k]=20*(k+1);
    for(unsigned cfa=0;cfa<4;cfa++){
        p.cfa=(FilmCfa)cfa;
        for(int step=-1;step<=2;step++){
            for(unsigned i=0;i<192;i++){
                unsigned phase=2*((i/16)&1)+(i&1);
                int black=(int)p.black[phase];
                raw[i]=step<0?black-1:black+step*(1000-black)/2;
            }
            FilmRawPrepared image={0};
            assert(film_raw_isp_prepare(&view,&p,&image)==FILM_OK);
            float expected=encoded(step<0?0.f:step*.5f);
            for(unsigned i=0;i<192;i++){
                FilmRgb q=image.pixels[i];
                assert(fabsf(q.r-expected)<1e-6f && fabsf(q.g-expected)<1e-6f &&
                       fabsf(q.b-expected)<1e-6f);
            }
            film_raw_prepared_free(&image);
        }
    }
    FilmRawPrepared image={0};
    p.black[3]=p.white;
    assert(film_raw_isp_prepare(&view,&p,&image)==FILM_INVALID);
}
static void isp(void)
{
    phase_levels();
    uint16_t raw[192],before[192];FilmRaw10View view={16,12,raw};
    for(unsigned cfa=0;cfa<4;++cfa){
        FilmRawIsp p=film_raw_isp_default();p.cfa=(FilmCfa)cfa;p.white=1000;
        for(unsigned y=0;y<12;++y)for(unsigned x=0;x<16;++x)raw[y*16+x]=100*(1+cfa_color(cfa,(y&1)*2+(x&1)));
        memcpy(before,raw,sizeof raw);FilmRawPrepared image={0};
        assert(film_raw_isp_prepare(&view,&p,&image)==FILM_OK);
        for(unsigned i=0;i<192;++i){assert(fabsf(image.pixels[i].r-encoded(.1f))<1e-6f);assert(fabsf(image.pixels[i].g-encoded(.2f))<1e-6f);assert(fabsf(image.pixels[i].b-encoded(.3f))<1e-6f);}
        assert(!memcmp(raw,before,sizeof raw));film_raw_prepared_free(&image);
        p.exposure_ev=1;p.wb[0]=2;
        assert(film_raw_isp_prepare(&view,&p,&image)==FILM_OK);
        assert(fabsf(image.pixels[30].r-encoded(.4f))<1e-6f);assert(fabsf(image.pixels[30].b-encoded(.6f))<1e-6f);
        film_raw_prepared_free(&image);
    }
    FilmRawIsp p=film_raw_isp_default();FilmRawPrepared image={0};
    for(unsigned i=0;i<192;++i)raw[i]=(i*37)%1024;
    assert(film_raw_isp_prepare(&view,&p,&image)==FILM_OK);
    for(unsigned y=0;y<12;++y)for(unsigned x=0;x<16;++x){
        FilmRgb q=image.pixels[y*16+x];float v[3]={q.r,q.g,q.b};
        assert(fabsf(v[cfa_color(0,(y&1)*2+(x&1))]-encoded(raw[y*16+x]/1023.f))<1e-6f);
    }
    film_raw_prepared_free(&image);
    for(unsigned i=0;i<192;++i)raw[i]=200;raw[34]=0;
    FilmRawBadPixel bad[2]={{2,2},{2,2}};p.bad_pixels=bad;p.bad_pixel_count=1;
    assert(film_raw_isp_prepare(&view,&p,&image)==FILM_OK);
    assert(fabsf(image.pixels[34].r-encoded(200/1023.f))<1e-6f && raw[34]==0);film_raw_prepared_free(&image);
    p.bad_pixel_count=2;assert(film_raw_isp_prepare(&view,&p,&image)==FILM_INVALID);
    p=film_raw_isp_default();p.white=0;assert(film_raw_isp_prepare(&view,&p,&image)==FILM_INVALID);
    p=film_raw_isp_default();p.wb[0]=NAN;assert(film_raw_isp_prepare(&view,&p,&image)==FILM_INVALID);
    p=film_raw_isp_default();
    memcpy(before,raw,sizeof raw);
    assert(film_raw_isp_prepare(&view,&p,(FilmRawPrepared *)raw)==FILM_INVALID);
    assert(film_raw_scene_prepare(&view,&p,NULL)==FILM_INVALID);
    assert(film_raw_scene_prepare(&view,&p,(FilmRawScene *)raw)==FILM_INVALID);
    union { FilmRawScene scene; FilmRawBadPixel defect[2]; } alias={0};
    p.bad_pixels=alias.defect;
    p.bad_pixel_count=1;
    assert(film_raw_scene_prepare(&view,&p,&alias.scene)==FILM_INVALID);
    assert(!alias.scene.pixels);
    p=film_raw_isp_default();
    assert(!memcmp(before,raw,sizeof raw));
    raw[0]=1024;assert(film_raw_isp_prepare(&view,&p,&image)==FILM_CORRUPT);
}
static float linear(float x){return x<=.04045f?x/12.92f:powf((x+.055f)/1.055f,2.4f);}

static void demosaic_edges(void)
{
    enum { W = 64, H = 48 };
    uint16_t raw[W*H];
    FilmRaw10View view = {W,H,raw};
    const uint16_t colors[8][3] = {
        {940,91,127}, {24,810,66}, {50,105,930}, {40,775,820},
        {800,48,760}, {910,842,28}, {760,412,250}, {250,460,760}
    };
    for (unsigned cfa = 0; cfa < 4; ++cfa) {
        FilmRawIsp isp = film_raw_isp_default();
        isp.cfa = (FilmCfa)cfa;
        for (unsigned axis = 0; axis < 3; ++axis) {
            for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < W; ++x) {
                unsigned position = axis == 0 ? x : axis == 1 ? y : x+y;
                raw[y*W+x] = ((position+1)/8)%2 ? 1023 : 810;
            }
            FilmRawScene scene = {0};
            assert(film_raw_scene_prepare(&view,&isp,&scene)==FILM_OK);
            double spread = 0;
            for (unsigned i = 0; i < W*H; ++i) {
                FilmRgb q = scene.pixels[i];
                spread += fmaxf(q.r,fmaxf(q.g,q.b)) - fminf(q.r,fminf(q.g,q.b));
                if (axis < 2) {
                    float expected = raw[i]/1023.f;
                    assert(fabsf(q.r-expected)<1e-6f && fabsf(q.g-expected)<1e-6f && fabsf(q.b-expected)<1e-6f);
                }
            }
            assert(spread/(W*H) < .025);
            film_raw_scene_free(&scene);
        }

        for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < W; ++x) {
            unsigned measured = cfa_color(cfa,(y%2)*2+x%2);
            raw[y*W+x] = colors[x/8][measured];
        }
        FilmRawScene scene = {0};
        assert(film_raw_scene_prepare(&view,&isp,&scene)==FILM_OK);
        double error = 0;
        for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < W; ++x) {
            FilmRgb q = scene.pixels[y*W+x];
            float r = fabsf(q.r-colors[x/8][0]/1023.f), g = fabsf(q.g-colors[x/8][1]/1023.f);
            float b = fabsf(q.b-colors[x/8][2]/1023.f);
            if (x%8 >= 2 && x%8 < 6) assert(r+g+b < 1e-6f);
            error += r+g+b;
        }
        assert(error/(3*W*H) < .045);
        film_raw_scene_free(&scene);
    }
    puts("PASS four CFA patterns, neutral highlight edges and saturated color patches");
}

static void diagonal_quality(void)
{
    enum { W=96, H=64 };
    uint16_t raw[W*H];
    FilmRaw10View view={W,H,raw};
    const int slopes[][2]={{1,1},{1,-1},{2,1},{1,2}};
    const unsigned levels[][2]={{28,780},{180,680},{810,1023}};
    double fringe=0, error=0, boundary=0;
    unsigned interior_count=0, boundary_count=0;
    for(unsigned cfa=0;cfa<4;cfa++)
        for(unsigned slope=0;slope<sizeof slopes/sizeof slopes[0];slope++)
            for(unsigned pair=0;pair<sizeof levels/sizeof levels[0];pair++)
                for(unsigned phase=0;phase<4;phase++){
                    for(int y=0;y<H;y++)for(int x=0;x<W;x++){
                        unsigned band=(unsigned)(128+slopes[slope][0]*x+slopes[slope][1]*y+(int)phase);
                        raw[y*W+x]=(uint16_t)levels[pair][(band/12)&1];
                    }
                    FilmRawIsp isp=film_raw_isp_default();isp.cfa=(FilmCfa)cfa;
                    FilmRawScene image={0};
                    assert(film_raw_scene_prepare(&view,&isp,&image)==FILM_OK);
                    for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){
                        unsigned i=y*W+x;
                        FilmRgb v=image.pixels[i];
                        const float components[]={v.r,v.g,v.b};
                        float target=raw[i]/1023.f;
                        unsigned measured=cfa_color(cfa,2*(y&1)+(x&1));
                        assert(fabsf(components[measured]-target)<1e-6f);
                        float spread=fmaxf(v.r,fmaxf(v.g,v.b))-fminf(v.r,fminf(v.g,v.b));
                        float delta=(fabsf(v.r-target)+fabsf(v.g-target)+fabsf(v.b-target))/3;
                        if(x<2||x+2>=W||y<2||y+2>=H){boundary+=delta;boundary_count++;}
                        else{fringe+=spread;error+=delta;interior_count++;}
                    }
                    film_raw_scene_free(&image);
                }
    /* Independent synthetic truth: test measured samples and each regime,
     * not just the improvement averaged over all four Bayer layouts. */
    assert(fringe/interior_count<.0003 && error/interior_count<.0001);
    assert(boundary/boundary_count<.0125);
    printf("Demosaic diagonals: mean fringe %.8f, interior MAE %.8f, boundary MAE %.8f\n",
           fringe/interior_count,error/interior_count,boundary/boundary_count);
    fflush(stdout);
}

static void local_and_offset(void)
{
    uint16_t raw[128*64];
    /* Two flat regions straddling the base grid, with stable RGB ratios. */
    for(unsigned y=0;y<64;++y)for(unsigned x=0;x<128;++x){
        unsigned c=cfa_color(0,(y&1)*2+(x&1));
        raw[y*128+x]=(x<64?32:256)*(c==0?1:c==1?2:3);
    }
    FilmRaw10View view={128,64,raw};FilmRawIsp p=film_raw_isp_default();
    FilmRawPrepared base={0},local={0};
    assert(film_raw_isp_prepare(&view,&p,&base)==FILM_OK);
    p.local_strength=1;p.local_limit_ev=.5f;
    assert(film_raw_isp_prepare(&view,&p,&local)==FILM_OK);
    for(unsigned i=0;i<128*64;++i){
        FilmRgb a=base.pixels[i],b=local.pixels[i];
        float gain=linear(b.g)/linear(a.g);
        assert(gain>=exp2f(-.5f)-1e-5f && gain<=exp2f(.5f)+1e-5f);
        assert(fabsf(linear(b.r)/linear(a.r)-gain)<1e-5f);
        assert(fabsf(linear(b.b)/linear(a.b)-gain)<1e-5f);
    }
    assert(local.pixels[16].g>base.pixels[16].g);
    assert(local.pixels[112].g<base.pixels[112].g);
    film_raw_prepared_free(&local);film_raw_prepared_free(&base);
    p.local_strength=0;p.ccm_offset[0]=-.01f;
    assert(film_raw_isp_prepare(&view,&p,&local)==FILM_OK);
    assert(fabsf(linear(local.pixels[16].r)-(32/1023.f-.01f))<1e-6f);
    film_raw_prepared_free(&local);
    p.ccm_offset[0]=0;p.lens_shading[0][3]=1;
    assert(film_raw_isp_prepare(&view,&p,&local)==FILM_OK);
    /* x=-1 edge is one stop brighter in red; green remains unchanged. */
    assert(fabsf(linear(local.pixels[0].r)-2*32/1023.f)<1e-6f);
    assert(fabsf(linear(local.pixels[0].g)-64/1023.f)<1e-6f);
    film_raw_prepared_free(&local);
    p.lens_shading[0][3]=NAN;
    assert(film_raw_isp_prepare(&view,&p,&local)==FILM_INVALID);
    p.lens_shading[0][3]=0;
    p.local_strength=NAN;assert(film_raw_isp_prepare(&view,&p,&local)==FILM_INVALID);
    p.local_strength=1;p.local_limit_ev=4.1f;assert(film_raw_isp_prepare(&view,&p,&local)==FILM_INVALID);
    p.local_limit_ev=1;p.ccm_offset[0]=INFINITY;assert(film_raw_isp_prepare(&view,&p,&local)==FILM_INVALID);
}
static void calibration_contract(void)
{
    FILE *f=fopen("tests/fixtures/calibration/display-color.f3isp","rb");assert(f);
    FilmRawIsp p=film_raw_isp_default();
    assert(film_raw_profile_load(f,&p)==FILM_OK);fclose(f);
    FilmRawIsp before=p;
    f=tmpfile();assert(f);fputs("F3ISP1 black nan 0 0 0",f);rewind(f);
    assert(film_raw_profile_load(f,&p)==FILM_CORRUPT);
    assert(!memcmp(&p,&before,sizeof p));fclose(f);
}
static void scene_headroom(void)
{
    uint16_t raw[16*12];for(unsigned y=0;y<12;++y)for(unsigned x=0;x<16;++x)raw[y*16+x]=x<8?800:900;
    FilmRaw10View view={16,12,raw};FilmRawIsp p=film_raw_isp_default();p.ccm[0]=p.ccm[4]=p.ccm[8]=4;
    FilmRawScene scene={0};
    assert(film_raw_scene_prepare(&view,&p,&scene)==FILM_OK);
    assert(scene.pixels[2].r>3 && scene.pixels[12].r>3.5f);
    FilmRgb before[192];memcpy(before,scene.pixels,sizeof before);
    FilmRecipe recipe=film_default_recipe();recipe.grain_amount=0;recipe.input_tone.value[FILM_TONE_EV]=-2;
    FilmDevelopCanvas a={0},b={0};FilmDevelopOptions o={0};
    assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&a)==FILM_OK);
    assert(a.pixels[12*3]>a.pixels[2*3]+2000); /* high values remain distinguishable after lowering EV */
    for(unsigned i=0;i<3;++i)assert(abs((int)a.pixels[2*3+i]-(int)lroundf(encoded(800/1023.f)*65535))<=2);
    o.raw_shoulder=.75f;
    assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&b)==FILM_OK);
    assert(!memcmp(before,scene.pixels,sizeof before));
    film_develop_canvas_free(&a);film_develop_canvas_free(&b);
    o.raw_midtones=NAN;assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&a)==FILM_INVALID);
    film_raw_scene_free(&scene);
    p.ccm_offset[0]=-1;p.ccm[0]=1;
    assert(film_raw_scene_prepare(&view,&p,&scene)==FILM_OK);
    assert(scene.pixels[2].r<0);film_raw_scene_free(&scene);
    /* Dense log ramp, all extreme scene-curve combinations remain monotone. */
    FilmRgb ramp[512];for(unsigned i=0;i<512;++i){float v=.18f*exp2f(-12+24*i/511.f);ramp[i]=(FilmRgb){v,v,v};}
    FilmRawScene synthetic={32,16,ramp};recipe.input_tone.value[FILM_TONE_EV]=0;
    for(int sh=-1;sh<=1;++sh)for(int mid=-1;mid<=1;++mid)for(int hi=-1;hi<=1;++hi){
        o=(FilmDevelopOptions){.raw_shadows=2.5f*sh,.raw_midtones=2.5f*mid,.raw_highlights=2.5f*hi,.raw_shoulder=.75f};
        assert(film_raw_scene_grade(&synthetic,&recipe,NULL,&o,&a)==FILM_OK);
        for(unsigned i=1;i<512;++i)assert(a.pixels[3*i]>=a.pixels[3*(i-1)]);
        film_develop_canvas_free(&a);
    }
}
static unsigned chroma16(const uint16_t *p)
{
    unsigned hi = p[0], lo = p[0];
    for (unsigned c = 1; c < 3; ++c) {
        if (p[c] > hi) hi = p[c];
        if (p[c] < lo) lo = p[c];
    }
    return hi - lo;
}

static void joint_color_protection(void)
{
    FilmRgb patches[16*12];
    FilmRawScene scene={16,12,patches};
    FilmRecipe recipe=film_default_recipe();
    recipe.grain_amount=0;
    for (unsigned i=0;i<192;++i) {
        const float y=.36f+(.7f-.36f)*(i%16)/15;
        patches[i]=i<16?(FilmRgb){y,y,y}:(FilmRgb){y*1.15f,y,y*.6f};
    }
    recipe.input_tone.value[FILM_TONE_EV]=2;
    for (int high=-1;high<=1;high++) {
        recipe.output_tone.value[FILM_TONE_MID]=.6f;
        recipe.output_tone.value[FILM_TONE_HIGH]=high;
        for (int color=-1;color<=1;color+=2) {
            recipe.tone.value[FILM_TONE_SATURATION]=color;
            FilmDevelopCanvas out={0};
            assert(film_raw_scene_grade(&scene,&recipe,NULL,NULL,&out)==FILM_OK);
            assert(out.pixels[45]>out.pixels[0]+100);
            for (unsigned i=0;i<16;++i) {
                const uint16_t *grey=out.pixels+3*i;
                const uint16_t *tinted=out.pixels+3*(16+i);
                assert(chroma16(grey)<=1 && grey[0]<UINT16_MAX);
                if(i) assert(grey[0]>grey[-3]);
                if(color>0) assert(tinted[0]>tinted[1] && tinted[1]>tinted[2]);
                else assert(chroma16(tinted)<=1);
            }
            film_develop_canvas_free(&out);
        }
    }

    /* Post EV + lifted curve shouldn't amplify small dark-tint error,
     * while a colored patch at the same light level still responds. */
    for(unsigned i=0;i<192;++i) patches[i]=(FilmRgb){.00204f,.002f,.00196f};
    patches[1]=(FilmRgb){.004f,.0013f,.0007f};
    patches[2]=(FilmRgb){.002f,.002f,.002f};
    recipe.input_tone.value[FILM_TONE_EV]=0;
    recipe.tone.value[FILM_TONE_EV]=2;
    recipe.output_tone=(FilmTone){0};
    recipe.output_tone.value[FILM_TONE_SHADOWS]=-.5f;
    recipe.tone.value[FILM_TONE_SATURATION]=0;
    FilmDevelopCanvas a={0},b={0};
    assert(film_raw_scene_grade(&scene,&recipe,NULL,NULL,&a)==FILM_OK);
    recipe.tone.value[FILM_TONE_SATURATION]=1;
    assert(film_raw_scene_grade(&scene,&recipe,NULL,NULL,&b)==FILM_OK);
    assert(chroma16(a.pixels)>8 && chroma16(b.pixels)==chroma16(a.pixels));
    assert(chroma16(b.pixels+3)>chroma16(a.pixels+3)+150);
    assert(chroma16(b.pixels+6)<=1);
    film_develop_canvas_free(&a);film_develop_canvas_free(&b);
    puts("PASS joint EV/curve/Color retains highlight steps and protects lifted near-neutral shadows");
}
static float energy_delta(const FilmDevelopCanvas *a,const FilmDevelopCanvas *b,unsigned x,unsigned y,unsigned c)
{
    size_t i=3*((size_t)y*a->width+x)+c;
    return film_srgb_decode_component(a->pixels[i]/65535.f)-film_srgb_decode_component(b->pixels[i]/65535.f);
}

static void halation_ev(void)
{
    enum {W=64,H=64};
    FilmRgb pixels[W*H],saved[W*H];
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        float v=(x>=32&&x<36&&y>=32&&y<36)?.55f:.02f;
        pixels[y*W+x]=(FilmRgb){v,v,v};
    }
    memcpy(saved,pixels,sizeof pixels);
    FilmRawScene scene={W,H,pixels};
    FilmRecipe recipe=film_default_recipe();
    FilmDevelopOptions off={.raw_shoulder=.72f},on=off;
    on.halation=true;
    float previous=0;
    for(int ev=-2;ev<=3;++ev){
        FilmDevelopCanvas a={0},b={0};
        recipe.input_tone.value[FILM_TONE_EV]=ev;
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&on,&a)==FILM_OK);
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&off,&b)==FILM_OK);
        float red=energy_delta(&a,&b,29,34,0);
        if(ev<=0)assert(!memcmp(a.pixels,b.pixels,W*H*3*sizeof(uint16_t)));
        else {
            assert(red>previous+.0002f && red<.02f);
            assert(fabsf(energy_delta(&a,&b,38,34,0)-red)<.0001f);
            assert(fabsf(energy_delta(&a,&b,29,34,1)/red-.27f)<.015f);
            assert(fabsf(energy_delta(&a,&b,29,34,2)/red-.06f)<.015f);
            assert(energy_delta(&a,&b,26,34,0)>0&&energy_delta(&a,&b,26,34,0)<red);
            assert(energy_delta(&a,&b,15,34,0)==0);
        }
        printf("RAW glow at EV %+d: neighboring red linear delta %.6f\n",ev,red);
        previous=red;
        film_develop_canvas_free(&a);film_develop_canvas_free(&b);
    }
    assert(!memcmp(pixels,saved,sizeof pixels));
    /* A corner light doesn't replicate outside the image or reach opposite sides. */
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        float v=(x<4&&y<4)?2:.02f;
        pixels[y*W+x]=(FilmRgb){v,v,v};
    }
    assert(film_raw_scene_halation(pixels,W,H)==FILM_OK);
    assert(pixels[5].r>.02f&&pixels[5].r<.04f&&pixels[5*W].r==pixels[5].r);
    assert(pixels[W*H-1].r==.02f);
}

static void grade(void)
{
    FilmRawPrepared prepared={16,12,calloc(192,sizeof(FilmRgb))};assert(prepared.pixels);
    for(unsigned i=0;i<192;++i)prepared.pixels[i]=(FilmRgb){.2f,.4f,.6f};
    FilmRgb before[192];memcpy(before,prepared.pixels,sizeof before);
    FilmRecipe p=film_default_recipe();FilmDevelopCanvas plain={0},look={0};
    assert(film_raw_grade_canvas(&prepared,&p,NULL,(FilmDevelopCanvas *)prepared.pixels)==FILM_INVALID);
    assert(!memcmp(before,prepared.pixels,sizeof before));
    assert(film_raw_grade_canvas(&prepared,&p,NULL,&plain)==FILM_OK);
    FilmLut lut={.size=17,.max={1,1,1},.samples=calloc(17*17*17,sizeof(FilmRgb))};assert(lut.samples);
    for(unsigned b=0;b<17;++b)for(unsigned g=0;g<17;++g)for(unsigned r=0;r<17;++r)lut.samples[r+17*g+289*b]=(FilmRgb){r/16.f,g/16.f,b/16.f};
    strcpy(p.lut_id,"identity");
    assert(film_raw_grade_canvas(&prepared,&p,&lut,&look)==FILM_OK);
    for(unsigned i=0;i<192*3;++i)assert(abs((int)plain.pixels[i]-(int)look.pixels[i])<=1);
    assert(!memcmp(before,prepared.pixels,sizeof before));film_develop_canvas_free(&look);
    for(unsigned i=0;i<17*17*17;++i)lut.samples[i]=(FilmRgb){.1f,.2f,.3f};
    p.output_tone.value[FILM_TONE_MID]=.5f;
    assert(film_raw_grade_canvas(&prepared,&p,&lut,&look)==FILM_OK);
    assert(memcmp(plain.pixels,look.pixels,192*3*sizeof(uint16_t)));
    FilmImage rendered={0};p.sharpness=1;
    assert(film_develop_canvas_render(&look,&p,NULL,true,&rendered)==FILM_OK);
    assert(rendered.width==16&&rendered.height==12);film_image_free(&rendered);
    film_develop_canvas_free(&plain);film_develop_canvas_free(&look);film_lut_free(&lut);
    assert(film_raw_grade_canvas(&prepared,&p,NULL,&plain)==FILM_STATE);
    film_raw_prepared_free(&prepared);
}
static void grain(void)
{
    FilmImage a={0},b={0};assert(film_image_alloc(&a,384,256,FILM_RGB24)==FILM_OK);assert(film_image_alloc(&b,384,256,FILM_RGB24)==FILM_OK);
    size_t bytes=384*256*3;memset(a.pixels,128,bytes);memset(b.pixels,128,bytes);
    FilmGrainProfile profile;FILE *f=fopen("romfs/grain/medium.f3g","rb");assert(f);
    assert(film_grain_profile_load(f,&profile)==FILM_OK);fclose(f);
    FilmLayeredGrain p={.amount=0,.size=1,.coarse=.5f,.shadow=1,.mid=1,.highlight=1,.reference_width=384,.seed=1616};
    assert(film_grain_layered(&a,&p,&profile)==FILM_OK);assert(!memcmp(a.pixels,b.pixels,bytes));
    p.amount=.5f;assert(film_grain_layered(&a,&p,&profile)==FILM_OK);
    assert(film_grain_layered(&b,&p,&profile)==FILM_OK);assert(!memcmp(a.pixels,b.pixels,bytes));
    double mean=0,square=0;for(unsigned i=0;i<384*256;++i){int d=(int)a.pixels[3*i]-128;mean+=d;square+=d*d;assert(a.pixels[3*i]==a.pixels[3*i+1]&&a.pixels[3*i]==a.pixels[3*i+2]);}
    mean/=384*256;square=sqrt(square/(384*256));assert(fabs(mean)<1.5 && square>4 && square<9);
    memset(b.pixels,128,bytes);p.seed++;
    assert(film_grain_layered(&b,&p,&profile)==FILM_OK);assert(memcmp(a.pixels,b.pixels,bytes));

    memset(a.pixels,0,bytes);assert(film_grain_layered(&a,&p,&profile)==FILM_OK);
    for(size_t i=0;i<bytes;++i)assert(!a.pixels[i]);
    memset(a.pixels,255,bytes);assert(film_grain_layered(&a,&p,&profile)==FILM_OK);
    for(size_t i=0;i<bytes;++i)assert(a.pixels[i]==255);
    printf("PASS layered grain deterministic density response: mean delta %.3f RMS %.3f\n",mean,square);
    film_image_free(&a);film_image_free(&b);
}
static void fused_matrices(void)
{
    uint16_t samples[192];
    for(unsigned i=0;i<192;i++)samples[i]=(i*139+13)%1024;
    FilmRaw10View view={16,12,samples};
    FilmRawScene base={0};
    FilmRawIsp neutral=film_raw_isp_default();
    assert(film_raw_scene_prepare(&view,&neutral,&base)==FILM_OK);
    FilmFrame frame={.shot_wb={133,128,105},.shot_ccm={421,-79,-79,-83,384,-30,-7,-106,375}};
    FilmRawIsp p;
    assert(film_shot_isp(&frame,&p)==FILM_OK);
    p.ccm_offset[0]=-.13f;p.ccm_offset[2]=.21f;
    for(int k=-1;k<=1;k++){
        p.exposure_ev=k*1.37f;
        p.lens_shading[1][1]=k*.45f;
        FilmRawScene result={0};
        assert(film_raw_scene_prepare(&view,&p,&result)==FILM_OK);
        for(unsigned i=0;i<192;i++){
            FilmRgb q=base.pixels[i],z=result.pixels[i];
            float v[]={q.r,q.g,q.b},actual[]={z.r,z.g,z.b};
            for(unsigned j=0;j<3;j++)v[j]=v[j]*p.wb[j]*exp2f(p.exposure_ev);
            v[1]*=exp2f(p.lens_shading[1][1]*(2.f*(i%16)/15-1));
            for(unsigned j=0;j<3;j++){
                float ref=p.ccm[3*j]*v[0]+p.ccm[3*j+1]*v[1]+p.ccm[3*j+2]*v[2]+p.ccm_offset[j];
                assert(fabsf(actual[j]-ref)<2e-6f);
            }
        }
        film_raw_scene_free(&result);
    }
    FilmRecipe r=film_default_recipe();
    r.white_balance=(FilmWhiteBalance){.kelvin=4900,.red=2,.blue=-1};
    r.input_tone.value[FILM_TONE_EV]=-.75f;
    FilmDevelopOptions o={.meter_ev=.27f};
    float m[3][3];
    assert(film_white_balance_matrix(r.white_balance,m)==FILM_OK);
    FilmDevelopCanvas fused={0},reference={0};
    assert(film_raw_scene_grade(&base,&r,NULL,&o,&fused)==FILM_OK);
    for(unsigned i=0;i<192;i++){
        FilmRgb q=base.pixels[i];float v[3];
        for(unsigned j=0;j<3;j++)
            v[j]=(q.r*m[j][0]+q.g*m[j][1]+q.b*m[j][2])*(exp2f(-.75f)*exp2f(.27f));
        base.pixels[i]=(FilmRgb){v[0],v[1],v[2]};
    }
    r=film_default_recipe();
    assert(film_raw_scene_grade(&base,&r,NULL,NULL,&reference)==FILM_OK);
    for(unsigned i=0;i<192*3;i++)assert(abs((int)fused.pixels[i]-reference.pixels[i])<=1);
    film_develop_canvas_free(&fused);film_develop_canvas_free(&reference);
    film_raw_scene_free(&base);
    puts("PASS fused sensor matrix and creative WB/EV against unfused reference");
}

static void ccm_trial(void)
{
    fused_matrices();
    FilmRawIsp isp=film_raw_isp_default();
    assert(film_darkroom_isp_valid(0) && film_darkroom_isp_valid(FILM_CCM_TRIAL));
    assert(!film_darkroom_isp_valid(1) && !film_darkroom_isp_valid(2) && !film_darkroom_isp_valid(4));
    assert(film_raw_ccm_trial(NULL)==FILM_INVALID);
    assert(film_raw_ccm_trial(&isp)==FILM_OK);
    uint16_t values[64];
    FilmRaw10View raw={8,8,values};
    for (int i=0;i<64;i++) values[i]=512;
    FilmRawScene scene={0};
    assert(film_raw_scene_prepare(&raw,&isp,&scene)==FILM_OK);
    for (int i=0;i<64;i++) {
        FilmRgb pixel=scene.pixels[i];
        assert(fabsf(pixel.r-512.f/1023)<1e-6f && fabsf(pixel.r-pixel.g)<1e-6f &&
               fabsf(pixel.g-pixel.b)<1e-6f);
    }
    film_raw_scene_free(&scene);
    for (int i=0;i<64;i++) values[i]=(i%2==0 && (i/8)%2==0)?1023:0;
    assert(film_raw_scene_prepare(&raw,&isp,&scene)==FILM_OK);
    FilmRgb red=scene.pixels[36];
    assert(fabsf(red.r-412.f/256)<1e-6f && fabsf(red.g+79.f/255)<1e-6f &&
           fabsf(red.b+7.f/256)<1e-6f);
    film_raw_scene_free(&scene);
}

static void display_range(void)
{
    FilmRgb pixels[16],samples[8];
    for(unsigned i=0;i<8;i++)samples[i]=(FilmRgb){i&1,(i>>1)&1,i>>2};
    FilmLut lut={.size=2,.max={1,1,1},.samples=samples};
    float stops[]={0,.18f,.79f,.8f,.81f,.9f,1,1.2f,1.5f,2,3,4,6,8,12,16};
    for(unsigned i=0;i<16;i++)pixels[i]=(FilmRgb){stops[i],stops[i]/2,stops[i]/4};
    FilmRawScene scene={4,4,pixels};
    FilmRecipe r=film_default_recipe();
    for(unsigned mode=0;mode<3;mode++){
        FilmDevelopCanvas a={0};
        r.profile.strength=mode==2?.5f:1;
        assert(film_raw_scene_grade(&scene,&r,mode?&lut:NULL,NULL,&a)==FILM_OK);
        for(unsigned i=1;i<16;i++){
            uint16_t *q=a.pixels+i*3;
            assert(q[0]>q[-3] && q[0]<65535);
            float red=linear(q[0]/65535.f);
            assert(fabsf(red-2*linear(q[1]/65535.f))<.0001f);
            assert(fabsf(red-4*linear(q[2]/65535.f))<.0001f);
            if(i<=3)assert(fabsf(red-stops[i])<.00004f);
        }
        film_develop_canvas_free(&a);
    }
    /* A signed, explicitly defined linear LUT must see the negative channel. */
    lut.min=(FilmRgb){-1,-1,-1};
    lut.has_transfer=true;
    lut.input=lut.output=FILM_LINEAR_SRGB;
    r.profile.strength=1;
    pixels[0]=(FilmRgb){-.5f,.5f,0};
    FilmDevelopCanvas a={0};
    assert(film_raw_scene_grade(&scene,&r,&lut,NULL,&a)==FILM_OK);
    assert(fabsf(linear(a.pixels[0]/65535.f)-.25f)<.00004f);
    film_develop_canvas_free(&a);
}

static void exposure_normalization(void)
{
    FilmRgb base[256], bracket[256], saved[256];
    FilmRawScene source={16,16,base}, changed={16,16,bracket};
    FilmRecipe recipe=film_default_recipe();
    FilmDevelopOptions a={0}, b={0};
    for(unsigned i=0;i<256;i++){
        float level=.04f+.0002f*i;
        base[i]=(FilmRgb){level*.8f,level,level*.9f};
        bracket[i]=(FilmRgb){2*base[i].r,2*base[i].g,2*base[i].b};
    }
    memcpy(saved,bracket,sizeof saved);
    assert(film_scene_meter(&source,&a.meter_ev)==FILM_OK);
    assert(film_scene_meter(&changed,&b.meter_ev)==FILM_OK);
    assert(fabsf(a.meter_ev-b.meter_ev-1)<1e-6f);
    FilmDevelopCanvas first={0}, second={0};
    assert(film_raw_scene_grade(&source,&recipe,NULL,&a,&first)==FILM_OK);
    assert(film_raw_scene_grade(&changed,&recipe,NULL,&b,&second)==FILM_OK);
    for(unsigned i=0;i<768;i++)assert(abs((int)first.pixels[i]-second.pixels[i])<=1);
    assert(memcmp(saved,bracket,sizeof saved)==0);
    film_develop_canvas_free(&first);film_develop_canvas_free(&second);

    float ev=9;
    for(unsigned i=0;i<256;i++)base[i]=(FilmRgb){.003f,.003f,.003f};
    assert(film_scene_meter(&source,&ev)==FILM_OK && ev==4);
    for(unsigned i=0;i<256;i++)base[i]=(FilmRgb){.72f,.72f,.72f};
    assert(film_scene_meter(&source,&ev)==FILM_OK && fabsf(ev+2)<1e-6f);
    for(unsigned i=0;i<256;i++)base[i]=i<170?(FilmRgb){1.2f,1.2f,1.2f}:
        i<192?(FilmRgb){0,0,0}:(FilmRgb){.09f,.09f,.09f};
    assert(film_scene_meter(&source,&ev)==FILM_OK && fabsf(ev-1)<1e-6f);
    for(unsigned i=192;i<240;i++)base[i]=(FilmRgb){1,1,1};
    ev=9;
    assert(film_scene_meter(&source,&ev)==FILM_STATE && ev==9);
    base[0].g=NAN;
    assert(film_scene_meter(&source,&ev)==FILM_CORRUPT && ev==9);
    puts("PASS bracket EV invariance and dark, bright, clipped-window and invalid-scene metering");
}

static void single_channel_reconstruction(void)
{
    enum { W=64,H=48 };
    uint16_t clipped[W*H];
    float truth[W*H];
    unsigned corrected=0;
    double original_error=0,recovered_error=0;
    FilmRaw10View raw={W,H,clipped};
    for(unsigned cfa=0;cfa<4;cfa++)for(unsigned target=0;target<3;target++){
        FilmRawIsp isp=film_raw_isp_default();isp.cfa=(FilmCfa)cfa;
        for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){
            float guide=fminf(.43f+.026f*x,.76f);
            float ref[3]={guide*.8f,guide*.8f,guide*.8f};
            ref[(target+1)%3]=guide;
            ref[target]=guide*1.72f;
            if(y>=H-7)ref[0]=ref[1]=ref[2]=1.4f;
            truth[y*W+x]=ref[target];
            unsigned measured=cfa_color(cfa,2*(y&1)+(x&1));
            clipped[y*W+x]=(uint16_t)lroundf(1023*fminf(1,ref[measured]));
        }
        FilmRawScene plain={0},fixed={0};
        assert(film_raw_scene_prepare(&raw,&isp,&plain)==FILM_OK);
        isp.recover_highlights=true;
        assert(film_raw_scene_prepare(&raw,&isp,&fixed)==FILM_OK);
        for(unsigned y=2;y<H-2;y++)for(unsigned x=2;x<W-2;x++){
            unsigned i=y*W+x;
            FilmRgb p=plain.pixels[i],q=fixed.pixels[i];
            float a[3]={p.r,p.g,p.b},b[3]={q.r,q.g,q.b};
            if(y>=H-4||x<4)assert(!memcmp(&p,&q,sizeof p)); /* all-clipped or no clipping */
            assert(b[(target+1)%3]==a[(target+1)%3]&&b[(target+2)%3]==a[(target+2)%3]);
            if(b[target]>a[target]){
                corrected++;
                assert(b[target]<=1.5f);
                original_error+=fabsf(a[target]-truth[i]);
                recovered_error+=fabsf(b[target]-truth[i]);
            }
        }
        film_raw_scene_free(&plain);film_raw_scene_free(&fixed);
    }
    assert(corrected>100 && recovered_error < .7*original_error);
    printf("Single channel RAW highlight: %u corrected; affected-channel MAE %.7f -> %.7f\n",
           corrected,original_error/corrected,recovered_error/corrected);
}

static void shoulder_continuity(void)
{
    FilmRgb pixels[16];
    FilmRawScene scene={4,4,pixels};
    FilmRecipe recipe=film_default_recipe();
    for(unsigned mode=0;mode<2;mode++){
        float knee=mode?.7f:.8f;
        const float offsets[]={-.10f,-.03f,-.01f,0,.01f,.03f,.10f,.2f,.3f,.4f,.6f,.8f,1,2,4,8};
        for(unsigned i=0;i<16;i++){
            float peak=knee+offsets[i];
            pixels[i]=(FilmRgb){peak,peak*.5f,peak*.25f};
        }
        FilmDevelopOptions options={.raw_shoulder=mode?knee:0};
        FilmDevelopCanvas canvas={0};
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&options,&canvas)==FILM_OK);
        float r[16];
        for(unsigned i=0;i<16;i++){
            const uint16_t *v=canvas.pixels+3*i;
            r[i]=linear(v[0]/65535.f);
            assert(fabsf(linear(v[1]/65535.f)-r[i]*.5f)<.00008f);
            assert(fabsf(linear(v[2]/65535.f)-r[i]*.25f)<.00008f);
            if(i)assert(r[i]>=r[i-1]);
        }
        assert(fabsf(r[3]-knee)<.00005f);
        assert(fabsf((r[3]-r[2])/.01f-1)<.015f);
        assert(fabsf((r[4]-r[3])/.01f-1)<.065f);
        assert(r[15]>.99f && r[15]<=1);
        film_develop_canvas_free(&canvas);
    }
    puts("PASS default and explicit highlight knees: linear-domain continuity, monotonicity and channel ratio");
}

static void meter_and_cache(void)
{
    FilmRgb pixels[256];
    FilmRawScene s={16,16,pixels};
    float ev;
    for(unsigned i=0;i<256;i++)pixels[i]=(FilmRgb){.09f,.09f,.09f};
    assert(film_scene_meter(&s,&ev)==FILM_OK && fabsf(ev-1)<.00001f);
    assert(film_scene_auto_balance(&s)==FILM_OK && fabsf(pixels[0].g-.09f)<.00001f);
    memset(pixels,0,sizeof pixels);
    assert(film_scene_meter(&s,&ev)==FILM_STATE && film_scene_auto_balance(&s)==FILM_STATE);
    FilmSceneCurve cache={0};
    FilmRecipe r=film_default_recipe();
    FilmDevelopOptions o={.raw_shadows=2.5f,.raw_midtones=-2.5f,.raw_highlights=2.5f};
    for(unsigned i=0;i<256;i++){
        float v=.18f*exp2f(i/16.f-8);
        pixels[i]=(FilmRgb){v*.8f,v,v*.7f};
    }
    FilmDevelopCanvas uncached={0},empty_cache={0};
    assert(film_raw_scene_grade(&s,&r,NULL,&o,&uncached)==FILM_OK);
    o.curve_cache=&cache;
    assert(film_raw_scene_grade(&s,&r,NULL,&o,&empty_cache)==FILM_OK);
    assert(!memcmp(uncached.pixels,empty_cache.pixels,768*sizeof *uncached.pixels));
    film_develop_canvas_free(&uncached);film_develop_canvas_free(&empty_cache);
    assert(film_bake_scene_curve(&cache,NAN,0,0)==FILM_INVALID&&!cache.ready);
    assert(film_bake_scene_curve(&cache,2.5f,-2.5f,2.5f)==FILM_OK);
    for(int j=0;j<2;j++){
        FilmDevelopCanvas a={0},b={0};
        o.curve_cache=NULL;
        assert(film_raw_scene_grade(&s,&r,NULL,&o,&a)==FILM_OK);
        o.curve_cache=&cache;
        assert(film_raw_scene_grade(&s,&r,NULL,&o,&b)==FILM_OK);
        for(unsigned i=0;i<768;i++)assert(abs((int)a.pixels[i]-b.pixels[i])<=(j?0:1));
        film_develop_canvas_free(&a);film_develop_canvas_free(&b);
        o.raw_midtones=.5f;
    }
}

static void all_baked_curve_extrema(void)
{
    enum { N=1024 };
    FilmRgb pixels[N];
    for(unsigned i=0;i<N;++i){
        float y=.18f*exp2f(-10+20*(i+.37f)/N);
        pixels[i]=(FilmRgb){.79f*y,y,1.19f*y};
    }
    FilmRawScene scene={32,32,pixels};
    FilmSceneCurve cache={0};
    FilmRecipe recipe=film_default_recipe();
    int maximum=0;
    for(int a=-1;a<=1;++a)for(int b=-1;b<=1;++b)for(int c=-1;c<=1;++c){
        FilmDevelopOptions o={.raw_shadows=2.5f*a,.raw_midtones=2.5f*b,.raw_highlights=2.5f*c};
        assert(film_bake_scene_curve(&cache,o.raw_shadows,o.raw_midtones,o.raw_highlights)==FILM_OK);
        assert(fabsf(cache.gains[0]-exp2f(o.raw_shadows))<1e-6f);
        assert(fabsf(cache.gains[6*FILM_CURVE_STEPS]-exp2f(o.raw_midtones))<1e-6f);
        assert(fabsf(cache.gains[12*FILM_CURVE_STEPS]-exp2f(o.raw_highlights))<1e-6f);
        FilmDevelopCanvas direct={0},baked={0};
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&direct)==FILM_OK);
        o.curve_cache=&cache;
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&baked)==FILM_OK);
        for(unsigned i=0;i<3*N;++i){
            int difference=abs((int)direct.pixels[i]-baked.pixels[i]);
            if(difference>maximum)maximum=difference;
        }
        film_develop_canvas_free(&direct);film_develop_canvas_free(&baked);
    }
    assert(maximum<=2);
    printf("Existing bake, 27 RAW curve extremes: max direct/baked RGB16 delta %d/65535\n",maximum);
}

static void reusable_preset_white(void)
{
    FilmDarkroomPreset preset=film_darkroom_preset_default();
    preset.recipe.white_balance=(FilmWhiteBalance){4200,2,-1};
    FilmDarkroomBake bake={0};
    assert(film_darkroom_bake(&preset,&bake)==FILM_OK&&bake.white.ready&&bake.curve.ready);
    FilmDarkroomBake unchanged=bake;
    FilmRgb pixels[32*16];
    FilmRawScene scene={32,16,pixels};
    for(unsigned i=0;i<512;++i)pixels[i]=(FilmRgb){.003f*i,.0019f*i,.0013f*i};
    for(unsigned i=0;i<3;++i){
        FilmRecipe recipe;FilmDevelopOptions o;
        assert(film_darkroom_prepare(&preset,&scene,NULL,&recipe,&o)==FILM_OK);
        recipe.input_tone.value[FILM_TONE_EV]=i==1?1.5f:-1.5f;
        o.meter_ev=i==1?-.5f:.5f;
        if(i==1)++recipe.white_balance.red; /* Mid-session edit must miss the WB cache. */
        FilmDevelopCanvas direct={0},baked={0};
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&direct)==FILM_OK);
        film_darkroom_use_bake(&bake,&o);
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&o,&baked)==FILM_OK);
        assert(!memcmp(direct.pixels,baked.pixels,3*512*sizeof(uint16_t)));
        assert(!memcmp(&bake,&unchanged,sizeof bake));
        film_develop_canvas_free(&direct);film_develop_canvas_free(&baked);
    }
    preset.shot_curve_mode=1;
    assert(film_darkroom_bake(&preset,&bake)==FILM_OK&&bake.white.ready&&!bake.curve.ready);
    preset.recipe.white_balance.kelvin=1;
    assert(film_darkroom_bake(&preset,&bake)==FILM_INVALID&&!bake.white.ready&&!bake.curve.ready);
    puts("PASS reusable preset creative WB stays bit-exact across EV/meter and rejects stale control keys");
}

/* Independent, per-pixel grid interpolation from before row reuse. */
static void local_exposure_reference(FilmRgb *rgb,unsigned w,unsigned h,float strength,float limit)
{
    unsigned gw=(w+31)/32,gh=(h+31)/32;
    float *grid=malloc((size_t)gw*gh*sizeof *grid),*gains=malloc((size_t)gw*gh*sizeof *gains);
    assert(grid&&gains);
    for(unsigned by=0;by<gh;++by)for(unsigned bx=0;bx<gw;++bx){
        float sum=0;unsigned count=0;
        for(unsigned y=by*32;y<h&&y<(by+1)*32;++y)for(unsigned x=bx*32;x<w&&x<(bx+1)*32;++x){
            FilmRgb a=rgb[(size_t)y*w+x];
            sum+=log2f(fmaxf(.2126f*a.r+.7152f*a.g+.0722f*a.b,1e-6f));++count;
        }
        grid[by*gw+bx]=sum/count;
    }
    for(unsigned y=0;y<gh;++y)for(unsigned x=0;x<gw;++x){
        float sum=0,weight=0,center=grid[y*gw+x];
        for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx){
            int xx=(int)x+dx,yy=(int)y+dy;if(xx<0||yy<0||xx>=(int)gw||yy>=(int)gh)continue;
            float a=grid[yy*gw+xx],d=a-center;
            float k=expf(-.25f*(dx*dx+dy*dy)-.5f*d*d);
            sum+=a*k;weight+=k;
        }
        gains[y*gw+x]=fminf(fmaxf(strength*(log2f(.18f)-sum/weight),-limit),limit);
    }
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        float fx=fminf(fmaxf(((float)x-15.5f)/32,0),gw-1),fy=fminf(fmaxf(((float)y-15.5f)/32,0),gh-1);
        unsigned x0=(unsigned)fx,y0=(unsigned)fy,x1=x0+1<gw?x0+1:x0,y1=y0+1<gh?y0+1:y0;
        fx-=x0;fy-=y0;
        float ev=(1-fy)*((1-fx)*gains[y0*gw+x0]+fx*gains[y0*gw+x1])+fy*((1-fx)*gains[y1*gw+x0]+fx*gains[y1*gw+x1]);
        float gain=exp2f(ev);FilmRgb *a=&rgb[(size_t)y*w+x];a->r*=gain;a->g*=gain;a->b*=gain;
    }
    free(grid);free(gains);
}

static void local_row_reuse(void)
{
    static const unsigned shapes[][2]={{4,4},{34,66},{130,6},{640,480},{2050,36}};
    FilmRecipe recipe=film_default_recipe();
    const FilmDevelopOptions options={.raw_local=.73f,.raw_local_limit=1.5f};
    for(unsigned k=0;k<sizeof shapes/sizeof shapes[0];++k){
        unsigned w=shapes[k][0],h=shapes[k][1];size_t n=(size_t)w*h;
        FilmRgb *raw=malloc(n*sizeof *raw),*gold=malloc(n*sizeof *gold);assert(raw&&gold);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            float v=.003f+.6f*((x*23+y*37)%197)/197;
            if((x/20+y/17)%3==0)v*=.03f;
            raw[(size_t)y*w+x]=(FilmRgb){v,v*.84f,v*.67f};
        }
        memcpy(gold,raw,n*sizeof *gold);
        local_exposure_reference(gold,w,h,options.raw_local,options.raw_local_limit);
        FilmRawScene a={w,h,raw},b={w,h,gold};FilmDevelopCanvas x={0},y={0};
        assert(film_raw_scene_grade(&a,&recipe,NULL,&options,&x)==FILM_OK);
        assert(film_raw_scene_grade(&b,&recipe,NULL,NULL,&y)==FILM_OK);
        assert(!memcmp(x.pixels,y.pixels,n*3*sizeof(uint16_t)));
        film_develop_canvas_free(&x);film_develop_canvas_free(&y);free(raw);free(gold);
    }
    puts("PASS exact local exposure against per-pixel reference: single cell, grid edges, VGA and wide fallback");
}

static void raw_grade_workspace(void)
{
    enum { SMALL=8*8,LARGE=40*24 };
    FilmRgb a[SMALL],b[LARGE],bad[LARGE],snapshot[LARGE];
    for(size_t i=0;i<SMALL;++i)a[i]=(FilmRgb){.025f+.004f*i,.02f+.003f*i,.03f+.002f*i};
    for(size_t i=0;i<LARGE;++i)b[i]=(FilmRgb){.02f+.001f*(i%400),.025f+.001f*(i%180),.11f+.003f*(i%350)};
    memcpy(bad,b,sizeof b);bad[615].b=NAN;
    memcpy(snapshot,b,sizeof b);
    FilmRawScene small={8,8,a},large={40,24,b},invalid={40,24,bad};
    FilmRecipe recipe=film_default_recipe();
    recipe.input_tone.value[FILM_TONE_EV]=1.3f;
    recipe.white_balance=(FilmWhiteBalance){5400,2,-1};
    FilmDevelopOptions opts={.halation=true,.raw_local=.25f,.raw_local_limit=.8f,
        .chroma_denoise=.35f,.raw_midtones=.33f,.raw_shoulder=.9f};
    FilmRawGradeScratch scratch={0};
    FilmDevelopCanvas expected={0},current={0},larger={0};
    assert(film_raw_scene_grade(&small,&recipe,NULL,&opts,&expected)==FILM_OK);
    opts.raw_grade_scratch=&scratch;
    assert(film_raw_scene_grade(&small,&recipe,NULL,&opts,&current)==FILM_OK);
    assert(scratch.capacity==SMALL && scratch.pixels);
    assert(!memcmp(expected.pixels,current.pixels,SMALL*3*sizeof(uint16_t)));
    film_develop_canvas_free(&current);

    assert(film_raw_scene_grade(&large,&recipe,NULL,&opts,&larger)==FILM_OK);
    assert(scratch.capacity==LARGE && scratch.pixels);
    FilmRgb *allocation=scratch.pixels;
    assert(film_raw_scene_grade(&invalid,&recipe,NULL,&opts,&current)==FILM_INVALID);
    assert(!current.pixels && !current.width && !current.height);
    assert(scratch.capacity==LARGE && scratch.pixels==allocation);
    assert(film_raw_scene_grade(&small,&recipe,NULL,&opts,&current)==FILM_OK);
    assert(scratch.pixels==allocation);
    assert(!memcmp(expected.pixels,current.pixels,SMALL*3*sizeof(uint16_t)));
    assert(!memcmp(b,snapshot,sizeof b));
    film_develop_canvas_free(&current);film_develop_canvas_free(&expected);

    film_raw_grade_scratch_free(&scratch);
    assert(!scratch.capacity&&!scratch.pixels);
    film_raw_grade_scratch_free(&scratch);
    opts.halation=false;opts.raw_local_limit=0;opts.chroma_denoise=0;
    assert(film_raw_scene_grade(&large,&recipe,NULL,&opts,&current)==FILM_OK);
    assert(!scratch.capacity&&!scratch.pixels); /* pointwise path uses no scratch */
    assert(memcmp(current.pixels,larger.pixels,LARGE*3*sizeof(uint16_t)));
    film_develop_canvas_free(&current);film_develop_canvas_free(&larger);
    assert(film_raw_scene_grade(&invalid,&recipe,NULL,&opts,&current)==FILM_INVALID);
    assert(!current.pixels&&!scratch.capacity&&!scratch.pixels);
    puts("PASS RAW grade scratch growth/reuse/release and A/B/error/A byte parity; pointwise grade uses no float frame");
}

static void validate_joint_boundaries(void)
{
    FilmDarkroomPreset p=film_darkroom_preset_default();
    FilmRecipe original=film_default_recipe(),selected=original;
    FilmDevelopOptions options={.meter_ev=.27f},before=options;
    FilmRgb pixels[16];
    for(unsigned i=0;i<16;++i)pixels[i]=(FilmRgb){.1f,.2f,.3f};
    FilmRawScene scene={4,4,pixels};

    p.recipe.input_tone.value[FILM_TONE_EV]=4;
    p.raw_shadows=-2.5f;p.raw_midtones=2.5f;p.raw_highlights=-2.5f;
    p.raw_shoulder=.95f;p.raw_local=1;
    p.recipe.grain_amount=1;p.grain_size=4;p.grain_shadow=0;p.grain_mid=2;p.grain_highlight=2;
    assert(film_darkroom_preset_validate(&p)==FILM_OK);
    FilmDarkroomBake bake={0};
    FilmDarkroomPreset good=p;
    const float illegal[]={NAN,INFINITY,-INFINITY,-.01f,1.01f};
    for(unsigned i=0;i<sizeof illegal/sizeof *illegal;++i){
        p=good;p.chroma_denoise=illegal[i];
        assert(film_darkroom_preset_validate(&p)==FILM_INVALID);
        assert(film_darkroom_bake(&p,&bake)==FILM_INVALID&&!bake.curve.ready&&!bake.white.ready);
        assert(film_darkroom_prepare(&p,&scene,NULL,&selected,&options)==FILM_INVALID);
        assert(selected.input_tone.value[FILM_TONE_EV]==original.input_tone.value[FILM_TONE_EV]);
        assert(options.meter_ev==before.meter_ev&&!options.layered_grain);
    }
    p=good;p.shot_curve_mode=1;
    assert(film_darkroom_prepare(&p,&scene,NULL,&selected,&options)==FILM_STATE);
    assert(selected.input_tone.value[FILM_TONE_EV]==0&&options.meter_ev==before.meter_ev);
    p.shot_curve_mode=4;
    assert(film_darkroom_prepare(&p,&scene,NULL,&selected,&options)==FILM_INVALID);
    p=good;p.raw_shoulder=.96f;
    assert(film_darkroom_prepare(&p,&scene,NULL,&selected,&options)==FILM_INVALID);
    p=good;p.grain_size=4.01f;
    assert(film_darkroom_prepare(&p,&scene,NULL,&selected,&options)==FILM_INVALID);

    FilmDevelopCanvas canvas={0};
    FilmLut invalid={.size=2,.max={0,1,1},.samples=pixels};
    assert(film_raw_scene_grade(&scene,&original,&invalid,NULL,&canvas)==FILM_INVALID&&!canvas.pixels);
    invalid.max.r=1;invalid.min.b=NAN;
    assert(film_raw_scene_grade(&scene,&original,&invalid,NULL,&canvas)==FILM_INVALID&&!canvas.pixels);
    invalid.min.b=0;invalid.has_transfer=true;invalid.input=(FilmTransfer)99;
    assert(film_raw_scene_grade(&scene,&original,&invalid,NULL,&canvas)==FILM_INVALID&&!canvas.pixels);
    options=(FilmDevelopOptions){.chroma_denoise=NAN};
    assert(film_raw_scene_grade(&scene,&original,NULL,&options,&canvas)==FILM_INVALID&&!canvas.pixels);
    assert(film_raw_scene_grade(&scene,&original,NULL,NULL,&canvas)==FILM_OK);
    FilmImage existing={0};
    assert(film_image_alloc(&existing,4,4,FILM_RGB24)==FILM_OK);
    uint8_t *old=existing.pixels;memset(old,0x67,4*4*3);
    assert(film_develop_canvas_render(&canvas,&original,NULL,false,&existing)==FILM_INVALID);
    assert(existing.pixels==old&&existing.pixels[0]==0x67);
    film_image_free(&existing);film_develop_canvas_free(&canvas);
    puts("PASS shared preset rejection is transactional; invalid LUT/denoise and owned output fail closed");
}

static void compiled_output_preset(void)
{
    FilmDarkroomPreset preset=film_darkroom_preset_default();
    preset.recipe.tone.value[FILM_TONE_EV]=1.2f;
    preset.recipe.tone.value[FILM_TONE_SATURATION]=.3f;
    preset.recipe.output_tone.value[FILM_TONE_SHADOWS]=-.6f;
    preset.recipe.output_tone.value[FILM_TONE_MID]=.4f;
    preset.recipe.output_tone.value[FILM_TONE_HIGH]=.8f;
    FilmDarkroomBake bake={0};
    assert(film_darkroom_bake(&preset,&bake)==FILM_OK&&bake.output.ready&&bake.output.curve_active);

    enum { W=32,H=16,N=W*H };
    FilmRgb rgb[N],snapshot[N];
    for(unsigned i=0;i<N;++i)rgb[i]=(FilmRgb){.0021f*i,.0014f*i,.0008f*i};
    memcpy(snapshot,rgb,sizeof rgb);
    FilmRawScene scene={W,H,rgb};
    FilmFrame legacy={.recipe=preset.recipe};
    assert(film_image_alloc(&legacy.source,W,H,FILM_RGB24)==FILM_OK);
    for(unsigned i=0;i<3*N;++i)legacy.source.pixels[i]=(uint8_t)((49u*i)%256u);
    uint16_t first[N*3];
    for(unsigned step=0;step<5;++step){
        FilmRecipe recipe=preset.recipe;
        if(step==1)recipe.output_tone.value[FILM_TONE_MID]=-1;
        if(step==2)recipe.tone.value[FILM_TONE_EV]=-1.31f;
        if(step==3){recipe.output_tone=(FilmTone){0};recipe.tone.value[FILM_TONE_EV]=4;}
        FilmDevelopGrade live=film_develop_grade_prepare(NULL,&recipe);
        FilmDevelopGrade compiled=film_develop_grade_prepare_baked(NULL,&recipe,&bake.output);
        assert(live.post_gain==compiled.post_gain&&live.output_active==compiled.output_active);
        assert(!memcmp(live.output_curve,compiled.output_curve,sizeof live.output_curve));
        FilmDevelopOptions opts={.meter_ev=step==0||step==4?.37f:-.32f};
        FilmDevelopCanvas a={0},b={0};
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&opts,&a)==FILM_OK);
        film_darkroom_use_bake(&bake,&opts);
        assert(opts.output_bake==&bake.output);
        assert(film_raw_scene_grade(&scene,&recipe,NULL,&opts,&b)==FILM_OK);
        assert(!memcmp(a.pixels,b.pixels,sizeof first));
        if(step==0)memcpy(first,b.pixels,sizeof first);
        else if(step==4)assert(!memcmp(first,b.pixels,sizeof first));
        else assert(memcmp(first,b.pixels,sizeof first));
        film_develop_canvas_free(&a);film_develop_canvas_free(&b);
        legacy.recipe=recipe;
        assert(film_develop_canvas(&legacy,NULL,NULL,&a)==FILM_OK);
        assert(film_develop_canvas(&legacy,NULL,&opts,&b)==FILM_OK);
        assert(!memcmp(a.pixels,b.pixels,sizeof first));
        film_develop_canvas_free(&a);film_develop_canvas_free(&b);
    }
    assert(!memcmp(snapshot,rgb,sizeof snapshot));
    film_frame_free(&legacy);
    preset.shot_curve_mode=1;
    assert(film_darkroom_bake(&preset,&bake)==FILM_OK&&!bake.curve.ready&&bake.output.ready);
    preset.recipe.tone.value[FILM_TONE_EV]=NAN;
    assert(film_darkroom_bake(&preset,&bake)==FILM_INVALID&&!bake.output.ready);
    puts("PASS exact static output coefficients on RAW and RGB; independent EV/curve edits fall back");
}

int main(void){compiled_output_preset();validate_joint_boundaries();local_row_reuse();raw_grade_workspace();exposure_normalization();shoulder_continuity();single_channel_reconstruction();meter_and_cache();all_baked_curve_extrema();reusable_preset_white();display_range();ccm_trial();half_scene_preview();unpack();isp();demosaic_edges();diagonal_quality();local_and_offset();calibration_contract();scene_headroom();joint_color_protection();halation_ev();grade();grain();puts("PASS RAW10 exact unpack, immutable ISP, four CFA patterns, exposure/WB, explicit repair, shared LUT/neutral canvas");return 0;}
