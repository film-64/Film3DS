#ifndef FILM_LUT_CATALOG_H
#define FILM_LUT_CATALOG_H
#include "film.h"
typedef struct {const char *directory;char name[256],key[64];} FilmLook;
typedef struct {FilmLook *looks;unsigned count;} FilmLookCatalog;
FilmStatus film_lut_catalog_key(const char *filename,char out[64]);
FilmStatus film_lut_catalog_scan(const char *,FilmLookCatalog *);
void film_lut_catalog_free(FilmLookCatalog *);
unsigned film_lut_catalog_find(const FilmLookCatalog *, const char *id);
FilmStatus film_lut_catalog_load(const FilmLook *, FilmLut *, FILE *log);
FilmStatus film_lut_catalog_resolve(const FilmLookCatalog *, FilmLut *, char cache_key[64],
                                    FilmRecipe *, const FilmLut **, FILE *log);
FilmStatus film_lut_install_missing(const char *,const char *,unsigned *);
#endif
