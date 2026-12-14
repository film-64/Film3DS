/* Dedicated replay executable. The Mac generates the reference files.
 * The device streams those files while developing the same local DNG. */
#include "raw_darkroom.h"
#include "film_runtime_contract.h"
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __3DS__
#include <3ds.h>
#endif

enum { SCENE, CANVAS, OUTPUT };
static const char *first_difference;
static FILE *report;
static bool stage(const char *dir,const char *name,const void *data,size_t count,int kind)
{
    char path[256];
    if(snprintf(path,sizeof path,"%s/%s",dir,name)>=(int)sizeof path)return false;
    size_t bytes=kind==SCENE?4:kind==CANVAS?2:1;
    _Static_assert(sizeof(FilmRgb)==12 && sizeof(float)==4,"packed RGB floats required");
#ifdef __3DS__
    FILE *file=fopen(path,"rb");
#else
    FILE *file=fopen(path,"wb");
#endif
    if(!file)return false;
    bool ok=true;
    unsigned changed=0;
    float peak=0;
    unsigned char block[2048];
    for(size_t i=0;ok&&i<count;){
        size_t n=count-i;
        if(n>sizeof block/bytes)n=sizeof block/bytes;
        const unsigned char *p=(const unsigned char *)data+i*bytes;
#ifdef __3DS__
        if(fread(block,bytes,n,file)!=n){ok=false;break;}
#else
        if(fwrite(p,bytes,n,file)!=n){ok=false;break;}
        memcpy(block,p,n*bytes);
#endif
        for(size_t j=0;j<n;j++){
            float d;
            if(kind==SCENE){
                float x,y;
                memcpy(&x,p+j*4,4);memcpy(&y,block+j*4,4);
                d=fabsf(x-y);
                if(!isfinite(d)){ok=false;break;}
            }else if(kind==CANVAS){
                uint16_t x,y;
                memcpy(&x,p+j*2,2);memcpy(&y,block+j*2,2);
                d=fabsf((float)x-y);
            }else d=fabsf((float)p[j]-block[j]);
            if(d>0)changed++;
            if(d>peak)peak=d;
        }
        i+=n;
    }
#ifdef __3DS__
    if(fgetc(file)!=EOF||ferror(file))ok=false;
#endif
    if(fclose(file))ok=false;
    if(!ok)return false;
    if(changed&&!first_difference)first_difference=name;
    printf("%s  changed %u  max %.8g\n",name,changed,(double)peak);
    return fprintf(report,"%s,%lu,%u,%.9g\n",name,(unsigned long)count,changed,(double)peak)>0&&!fflush(report);
}

static bool replay(const char *src,const char *dst)
{
    if(!film_runtime_source_valid("film-device-isp-replay/v1")||mkdir(dst,0777))return false;
    char path[256];
    snprintf(path,sizeof path,"%s/stages.csv",dst);
    report=fopen(path,"w");
    if(!report)return false;
    FilmFrame f={0};FilmRawIsp isp;FilmRawScene scene={0};
    FilmDevelopCanvas canvas={0};FilmImage rgb={0};
    const char *step="DNG";
    snprintf(path,sizeof path,"%s/shot.dng",src);
    FilmStatus s=film_frame_read(path,&f);
    if(s!=FILM_OK)goto done;
    if(f.source.width!=640||f.source.height!=480){s=FILM_CORRUPT;goto done;}
    step="WB+CCM";
    s=film_shot_isp(&f,&isp);
    if(s!=FILM_OK)goto done;
    FilmDevelopOptions options={.raw_isp=&isp};
    fprintf(report,"stage,values,changed,max_abs\n");
    step="scene";
    s=film_raw_frame_scene(&f,&options,&scene);
    if(s!=FILM_OK)goto done;
    size_t count=640*480*3;
    if(!stage(src,step,scene.pixels,count,SCENE)){s=FILM_IO;goto done;}
    step="RGB16";
    s=film_raw_scene_grade("film-raw-scene-grade/v1",&scene,&f.recipe,NULL,NULL,&canvas);
    if(s!=FILM_OK)goto done;
    if(!stage(src,step,canvas.pixels,count,CANVAS)){s=FILM_IO;goto done;}
    step="RGB24";
    s=film_develop_canvas_render(&canvas,&f.recipe,NULL,false,&rgb);
    if(s!=FILM_OK)goto done;
    if(rgb.width!=640||rgb.height!=480||rgb.format!=FILM_RGB24){s=FILM_CORRUPT;goto done;}
    if(!stage(src,step,rgb.pixels,count,OUTPUT)){s=FILM_IO;goto done;}
    step="JPEG";
    snprintf(path,sizeof path,"%s/output.jpg",dst);
    s=film_jpeg_write_darkroom(path,&rgb);
done:
    printf("%s: %s\n",step,film_status_name(s));
    if(s==FILM_OK)printf("First difference: %s\n",first_difference?first_difference:"none");
    fprintf(report,"%s,0,0,%d\n",step,s);
    bool ok=!ferror(report)&&s==FILM_OK;
    if(fclose(report))ok=false;
    film_image_free(&rgb);film_develop_canvas_free(&canvas);film_raw_scene_free(&scene);film_frame_free(&f);
    return ok;
}
#ifdef __3DS__
int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP,NULL);
    printf("Film3DS / ISP replay - no camera\n");
    char dir[112];
    snprintf(dir,sizeof dir,"sdmc:/3ds/Film3DS/debug/ISP-%llu",(unsigned long long)osGetTime());
    mkdir("sdmc:/3ds",0777);mkdir("sdmc:/3ds/Film3DS",0777);mkdir("sdmc:/3ds/Film3DS/debug",0777);
    bool mounted=R_SUCCEEDED(romfsInit());
    bool ok=mounted&&replay("romfs:",dir);
    printf("%s\n%s\nSTART to exit\n",ok?"Replay complete":"Replay failed",dir);
    while(aptMainLoop()){
        hidScanInput();
        if(hidKeysDown()&KEY_START)break;
        gfxFlushBuffers();gfxSwapBuffers();gspWaitForVBlank();
    }
    if(mounted)romfsExit();
    gfxExit();return !ok;
}
#else
int main(int argc,char **argv){return argc!=3||!replay(argv[1],argv[2]);}
#endif
