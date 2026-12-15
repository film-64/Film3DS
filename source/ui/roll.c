#include "roll.h"
#include "debug.h"
#include <dirent.h>
#include <stdlib.h>
#include "film_runtime_contract.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

size_t film_roll_grid_first(size_t first, size_t selection, size_t count)
{
    if (!count) return 0;
    if (selection >= count) selection = count - 1;
    size_t row = selection / FILM_ROLL_COLUMNS;
    size_t first_row = first / FILM_ROLL_COLUMNS;
    if (row < first_row) first_row = row;
    else if (row - first_row >= FILM_ROLL_ROWS) first_row = row - FILM_ROLL_ROWS + 1;
    return first_row * FILM_ROLL_COLUMNS;
}

size_t film_roll_grid_move(size_t selection, size_t count, int dx, int dy)
{
    if (!count) return 0;
    if (selection >= count) selection = count - 1;
    if ((dy < 0 && selection < FILM_ROLL_COLUMNS) ||
        (dy > 0 && selection/FILM_ROLL_COLUMNS == (count-1)/FILM_ROLL_COLUMNS)) dy = 0;
    int step = ((dx > 0) - (dx < 0)) + ((dy > 0) - (dy < 0))*FILM_ROLL_COLUMNS;
    /* A missing cell in the final row is not selectable; down lands on its last photo. */
    if (step < 0) return (size_t)-step > selection ? 0 : selection - (size_t)-step;
    return (size_t)step >= count - selection ? count - 1 : selection + (size_t)step;
}

bool film_roll_grid_touch(size_t first, size_t count, unsigned x, unsigned y, size_t *selection)
{
    if (!selection || first >= count || x<FILM_ROLL_GRID_X || y<FILM_ROLL_GRID_Y) return false;
    x-=FILM_ROLL_GRID_X;y-=FILM_ROLL_GRID_Y;
    if (x>=FILM_ROLL_COLUMNS*FILM_ROLL_CELL || y>=FILM_ROLL_ROWS*FILM_ROLL_CELL ||
        x%FILM_ROLL_CELL>=FILM_ROLL_SQUARE || y%FILM_ROLL_CELL>=FILM_ROLL_SQUARE) return false;
    unsigned offset=(y/FILM_ROLL_CELL)*FILM_ROLL_COLUMNS+x/FILM_ROLL_CELL;
    if (offset >= count - first) return false;
    *selection = first + offset;
    return true;
}

void film_roll_sync(FilmRoll *roll, const FilmUi *ui)
{
    roll->first = (unsigned)film_roll_grid_first(roll->first, ui->selection, ui->photos);
}

void film_roll_move(FilmRoll *roll, FilmUi *ui, int dx, int dy)
{
    if (!ui->photos || roll->deleting) return;
    ui->selection = (unsigned)film_roll_grid_move(ui->selection, ui->photos, dx, dy);
    film_roll_sync(roll, ui);
}

bool film_roll_touch(FilmRoll *roll, FilmUi *ui, unsigned x, unsigned y)
{
    size_t selection;
    if (roll->deleting || !film_roll_grid_touch(roll->first, ui->photos, x, y, &selection)) return false;
    ui->selection = (unsigned)selection;
    return true;
}

FilmStatus film_roll_request_delete(FilmRoll *roll, const FilmUi *ui, const uint16_t *ids, unsigned count)
{
    if (!film_runtime_source_valid("film-roll-delete/v1")) return FILM_STATE;
    if (!roll || !ui || !ids || !count || count!=ui->photos || ui->selection>=count ||
        !ids[ui->selection] || ids[ui->selection]>9999) return FILM_STATE;
    roll->pending_index=ui->selection;roll->pending_id=ids[ui->selection];roll->deleting=true;
    return FILM_OK;
}

void film_roll_cancel_delete(FilmRoll *roll)
{
    roll->deleting=false;roll->pending_id=roll->pending_index=0;
}

FilmRollDeleteInput film_roll_delete_input(uint32_t down,uint32_t confirm,uint32_t cancel,uint32_t actions)
{
    if(down&cancel)return ROLL_DELETE_CANCEL;
    return (down&actions)==confirm?ROLL_DELETE_CONFIRM:ROLL_DELETE_WAIT;
}

bool film_roll_export_name_valid(const char *name)
{
    if (!name || strlen(name) != FILM_ROLL_EXPORT_NAME_BYTES - 1 ||
        (name[0] != 'R' && name[0] != 'V') || name[5] != '-' || strcasecmp(name + 10, ".JPG")) return false;
    for (unsigned i = 1; i < 10; ++i)
        if (i != 5 && (name[i] < '0' || name[i] > '9')) return false;
    return memcmp(name + 1, "0000", 4) && memcmp(name + 6, "0000", 4);
}

FilmStatus film_roll_delete_export(const char *directory, const char *name)
{
    if (!film_runtime_source_valid("film-roll-export-delete/v1")) return FILM_STATE;
    if (!directory || !*directory || !film_roll_export_name_valid(name)) return FILM_INVALID;
    size_t length = strlen(directory);
    const char *separator = directory[length - 1] == '/' ? "" : "/";
    char path[512];
    int written = snprintf(path, sizeof path, "%s%s%s", directory, separator, name);
    if (written < 0 || (size_t)written >= sizeof path) return FILM_INVALID;
    struct stat info;
    if (stat(path, &info) || !S_ISREG(info.st_mode)) return FILM_IO;
    return unlink(path) == 0 ? FILM_OK : FILM_IO;
}

FilmStatus film_roll_original_path(char *path,size_t capacity,const char *directory,unsigned id)
{
    if(!path||!capacity)return FILM_INVALID;
    path[0]=0;if(!directory||!*directory||!id||id>9999)return FILM_INVALID;
    size_t n=strlen(directory);while(n&&directory[n-1]=='/')--n;
    if(n>4096)return FILM_INVALID;
    int written=snprintf(path,capacity,"%.*s/ROLL%04u.DNG",(int)n,directory,id);
    if(written<0||(size_t)written>=capacity)return FILM_INVALID;
    struct stat st;if(stat(path,&st)==0)return FILM_OK;
    if(errno!=ENOENT)return FILM_IO;
    memcpy(path+strlen(path)-3,"F3S",3);
    if(stat(path,&st)==0)return FILM_OK;
    if(errno!=ENOENT)return FILM_IO;
    memcpy(path+strlen(path)-3,"DNG",3);return FILM_OK;
}

FilmStatus film_roll_confirm_delete(FilmRoll *roll, FilmUi *ui, uint16_t *ids, unsigned *count,
                                    const char *directory,const char *previews)
{
    if (!film_runtime_source_valid("film-roll-delete/v1")) return FILM_STATE;
    if (!roll || !ui || !ids || !count || !directory || !previews || !roll->deleting) return FILM_STATE;
    unsigned index=roll->pending_index,id=roll->pending_id;
    film_roll_cancel_delete(roll); /* One confirmation permits only one attempt. */
    if (!*count || *count!=ui->photos || index>=*count || ui->selection!=index ||
        ids[index]!=id || !id || id>9999) return FILM_STATE;
    char path[512];
    if(film_roll_original_path(path,sizeof path,directory,id)!=FILM_OK)return FILM_INVALID;
    struct stat st;
    if (stat(path,&st)!=0 || !S_ISREG(st.st_mode)) return FILM_IO;
    char derived[512];
    if(film_roll_original_path(derived,sizeof derived,previews,id)!=FILM_OK)return FILM_INVALID;
    const char *extensions[]={"JPG","F3I","F3C","F3E","F3Y"};
    for(unsigned i=0;i<sizeof extensions/sizeof *extensions;++i){
        memcpy(derived+strlen(derived)-3,extensions[i],3);
        if(unlink(derived)!=0&&errno!=ENOENT)return FILM_IO;
    }
    char duplicate[512];memcpy(duplicate,path,strlen(path)+1);
    memcpy(duplicate+strlen(duplicate)-3,!strcmp(path+strlen(path)-3,"DNG")?"F3S":"DNG",3);
    if(unlink(duplicate)!=0&&errno!=ENOENT)return FILM_IO;
    if(unlink(path)!=0)return FILM_IO;
    memmove(ids+index,ids+index+1,(*count-index-1)*sizeof *ids);
    --*count;ids[*count]=0;ui->photos=*count;
    ui->selection=!*count?0:index<*count?index:*count-1;
    film_roll_sync(roll,ui);
    return FILM_OK;
}

unsigned film_roll_scan_originals(const char *directory, uint16_t ids[FILM_ROLL_MAX_PHOTOS], unsigned *next_number)
{
    bool exists[FILM_ROLL_MAX_PHOTOS + 1] = {false};
    DIR *dir = opendir(directory);
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            unsigned id;
            char suffix;
            if (strlen(entry->d_name) == 12 && sscanf(entry->d_name, "ROLL%4u%*4s%c", &id, &suffix) == 1 &&
                id > 0 && id <= FILM_ROLL_MAX_PHOTOS && (!strcmp(entry->d_name + 8, ".F3S")||!strcmp(entry->d_name + 8, ".DNG"))) exists[id] = true;
        }
        closedir(dir);
    }
    unsigned count = 0;
    *next_number = 1;
    for (unsigned i = 1; i <= FILM_ROLL_MAX_PHOTOS; ++i) {
        if (exists[i]) {
            ids[count++] = i;
            *next_number = i + 1;
        }
    }
    return count;
}

static int compare_export_names(const void *a, const void *b)
{
    const FilmRollExport *first = a, *second = b;
    return strcmp(first->name, second->name);
}

FilmStatus film_roll_scan_exports(const char *directory, FilmRollExport **out, size_t *out_count)
{
    if (!directory || !out || !out_count) return FILM_INVALID;
    DIR *dir = opendir(directory);
    if (!dir) return FILM_IO;
    size_t count = 0, capacity = 0;
    FilmRollExport *files = NULL;
    FilmStatus status = FILM_OK;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) status = FILM_IO;
            break;
        }
        if (!film_roll_export_name_valid(entry->d_name)) continue;
        if (count == capacity) {
            if (capacity > SIZE_MAX / (2 * sizeof *files)) { status = FILM_NOMEM; break; }
            capacity = capacity ? capacity * 2 : 32;
            void *grown = realloc(files, capacity * sizeof *files);
            if (!grown) { status = FILM_NOMEM; break; }
            files = grown;
        }
        memcpy(files[count].name, entry->d_name, FILM_ROLL_EXPORT_NAME_BYTES);
        files[count++].marked = false;
    }
    if (closedir(dir) && status == FILM_OK) status = FILM_IO;
    if (status != FILM_OK) { free(files); return status; }
    if (count > 1) qsort(files, count, sizeof *files, compare_export_names);
    free(*out);
    *out = files;
    *out_count = count;
    return FILM_OK;
}

size_t film_roll_marked_exports(const FilmRollExport *files, size_t count)
{
    size_t marked = 0;
    for (size_t i = 0; i < count; ++i) marked += files[i].marked;
    return marked;
}

size_t film_roll_delete_exports(const char *directory, FilmRollExport *files, size_t *count,
                                size_t *selection, FILE *log)
{
    bool batch = film_roll_marked_exports(files, *count) != 0;
    size_t next = 0, removed = 0, next_selection = *selection;
    for (size_t i = 0; i < *count; ++i) {
        FilmRollExport *item = &files[i];
        bool target = batch ? item->marked : i == *selection;
        if (target) {
            FilmStatus status = film_roll_delete_export(directory, item->name);
            if (status == FILM_OK) {
                ++removed;
                if (i < *selection) --next_selection;
                continue;
            }
            film_log(log, item->name, status, 0);
        }
        files[next++] = *item;
    }
    *count = next;
    *selection = next ? (next_selection < next ? next_selection : next - 1) : 0;
    return removed;
}
