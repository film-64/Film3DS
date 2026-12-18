#include "lut_catalog.h"
#include "storage_internal.h"
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static bool cube(const char *name){size_t n=strlen(name);return n>5&&n<256&&!strcasecmp(name+n-5,".cube");}
FilmStatus film_lut_catalog_key(const char *filename,char out[64])
{
    if(!filename||!out||strchr(filename,'/')||!cube(filename))return FILM_INVALID;
    if(strlen(filename)<64)strcpy(out,filename);
    else {
        uint64_t hash=UINT64_C(14695981039346656037);
        for(const unsigned char *p=(const unsigned char *)filename;*p;++p){
            hash^=*p;hash*=UINT64_C(1099511628211);
        }
        snprintf(out,64,"cube:%016" PRIx64,hash);
    }
    return FILM_OK;
}
static bool path(char out[768],const char *directory,const char *name)
{int n=snprintf(out,768,"%s%s%s",directory,directory[strlen(directory)-1]=='/'?"":"/",name);return n>0&&n<768;}
static int order(const void *a,const void *b){return strcasecmp(((const FilmLook *)a)->name,((const FilmLook *)b)->name);}
void film_lut_catalog_free(FilmLookCatalog *c){if(c){free(c->looks);*c=(FilmLookCatalog){0};}}
FilmStatus film_lut_catalog_scan(const char *directory,FilmLookCatalog *out)
{
    if(!directory||!*directory||!out||out->looks||out->count)return FILM_INVALID;
    DIR *d=opendir(directory);if(!d)return FILM_IO;FilmLookCatalog result={0};FilmStatus s=FILM_OK;struct dirent *e;
    while((e=readdir(d))){if(!cube(e->d_name))continue;char name[768];struct stat st;
        if(!path(name,directory,e->d_name)){s=FILM_INVALID;break;}
        if(stat(name,&st)){s=FILM_IO;break;}if(!S_ISREG(st.st_mode))continue;
        if(result.count==UINT32_MAX||(size_t)result.count+1>SIZE_MAX/sizeof(FilmLook)){s=FILM_NOMEM;break;}
        FilmLook *items=realloc(result.looks,((size_t)result.count+1)*sizeof *items);if(!items){s=FILM_NOMEM;break;}result.looks=items;
        FilmLook *look=&items[result.count];*look=(FilmLook){.directory=directory};strcpy(look->name,e->d_name);
        s=film_lut_catalog_key(e->d_name,look->key);
        if(s!=FILM_OK)break;
        for(unsigned i=0;i<result.count;++i)if(!strcmp(items[i].key,look->key)){s=FILM_STATE;break;}
        if(s!=FILM_OK)break;++result.count;
    }
    if(closedir(d))s=FILM_IO;
    if(s!=FILM_OK){film_lut_catalog_free(&result);return s;}
    if(result.count)qsort(result.looks,result.count,sizeof *result.looks,order);*out=result;return FILM_OK;
}
FilmStatus film_lut_install_missing(const char *bundled,const char *directory,unsigned *installed)
{
    if(!installed)return FILM_INVALID;
    *installed=0;
    if(!bundled||!*bundled||!directory||!*directory)return FILM_INVALID;
    FilmLookCatalog catalog={0};
    FilmStatus s=film_lut_catalog_scan(bundled,&catalog);
    /* An intentionally LUT-free ROMFS has no luts/ directory. It must not
     * report an import failure or touch existing user-managed SD LUTs. */
    if(s==FILM_IO){
        struct stat st;
        if(stat(bundled,&st)!=0&&errno==ENOENT)return FILM_OK;
    }
    if(s!=FILM_OK)return s;
    for(unsigned i=0;s==FILM_OK&&i<catalog.count;++i){char from[768],to[768];struct stat st;
        if(!path(from,bundled,catalog.looks[i].name)||!path(to,directory,catalog.looks[i].name)){s=FILM_INVALID;break;}
        if(!stat(to,&st)){if(!S_ISREG(st.st_mode))s=FILM_IO;continue;}if(errno!=ENOENT){s=FILM_IO;break;}
        FILE *input=fopen(from,"rb");if(!input){s=FILM_IO;break;}FilmWrite write;s=film_write_begin(&write,to);
        if(s==FILM_OK){uint8_t bytes[4096];size_t n;while((n=fread(bytes,1,sizeof bytes,input)))if(fwrite(bytes,1,n,write.file)!=n){s=FILM_IO;break;}
            if(ferror(input))s=FILM_IO;if(fclose(input))s=FILM_IO;s=film_write_end(&write,s);if(s==FILM_OK)++*installed;
        }else fclose(input);
    }
    film_lut_catalog_free(&catalog);return s;
}

unsigned film_lut_catalog_find(const FilmLookCatalog *catalog, const char *id)
{
    for (unsigned i = 0; i < catalog->count; ++i)
        if (!strcmp(id, catalog->looks[i].key)) return i + 1;
    return 0;
}

FilmStatus film_lut_catalog_load(const FilmLook *look, FilmLut *lut, FILE *log)
{
    char filename[768];
    if (!path(filename, look->directory, look->name)) return FILM_INVALID;
    unsigned line = 0;
    FilmStatus status = film_lut_load_path(filename, lut, &line);
    if (status != FILM_OK && log) fprintf(log, "%s line %u\n", look->name, line);
    return status;
}

FilmStatus film_lut_catalog_resolve(const FilmLookCatalog *catalog, FilmLut *lut, char cache_key[64],
                                    FilmRecipe *recipe, const FilmLut **selected, FILE *log)
{
    const char *key = recipe->lut_id;
    if (!key[0] || recipe->profile.strength <= 0) return FILM_OK;
    if (!lut->samples || strcmp(cache_key, key)) {
        unsigned index = film_lut_catalog_find(catalog, key);
        if (!index) return FILM_IO;
        film_lut_free(lut);
        cache_key[0] = 0;
        FilmStatus status = film_lut_catalog_load(&catalog->looks[index-1], lut, log);
        if (status != FILM_OK) return status;
        snprintf(cache_key, sizeof recipe->lut_id, "%s", key);
    }
    if (lut->has_transfer) {
        recipe->profile.input = lut->input;
        recipe->profile.output = lut->output;
    }
    *selected = lut;
    return FILM_OK;
}
