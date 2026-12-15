#include "preview_texture.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    unsigned w=0,h=0;
    film_preview_texture_dims(640,480,&w,&h);assert(w==256&&h==192);
    film_preview_texture_dims(480,480,&w,&h);assert(w==192&&h==192);
    film_preview_texture_dims(640,360,&w,&h);assert(w==256&&h==144);
    film_preview_texture_dims(600,400,&w,&h);assert(w==256&&h==171);
    film_preview_texture_dims(300,400,&w,&h);assert(w==144&&h==192);
    film_preview_texture_dims(0,0,&w,&h);assert(w==256&&h==192);
    film_preview_texture_dims(4096,1,&w,&h);assert(w==256&&h>=1);
    puts("Darkroom image aperture: native ratio for 4:3, 1:1, 16:9, 3:2, 3:4 OK");
    assert(film_preview_texture_offset(0,0,64)==0);
    assert(film_preview_texture_offset(1,0,64)==1);
    assert(film_preview_texture_offset(0,1,64)==2);
    assert(film_preview_texture_offset(7,7,64)==63);
    assert(film_preview_texture_offset(8,0,64)==64);
    assert(film_preview_texture_offset(0,8,64)==512);
    unsigned char visited[64*64]={0};
    for (unsigned y=0;y<64;++y)
        for (unsigned x=0;x<64;++x) {
            unsigned offset=film_preview_texture_offset(x,y,64);
            assert(offset<sizeof visited && !visited[offset]);
            visited[offset]=1;
        }
    puts("PASS texture Morton offsets are unique across all tiles");
    return 0;
}
